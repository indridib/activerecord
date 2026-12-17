#!/usr/bin/env python3
"""Install activerecord through the overlay port and build against it (docs/hardening.md check 9).

Usage: check_vcpkg_port.py {local|tag} <work-dir> [--hash-probe]

  local  builds the port from this checkout (a copy of the port whose fetch is replaced
         by set(SOURCE_PATH <repo>)); runs this platform's rows of the local matrix.
  tag    builds the unmodified port, which downloads the release tag and checks its
         SHA512. --hash-probe also requires a copy with a corrupted SHA512 to fail.

Every row starts from empty row directories under <work-dir> and uses
--binarysource=clear. A row passes when vcpkg exits 0 and prints no warning diagnostic
(WARNING_RE, any case: "warning:", "CMake Warning at", "warning C4996:") outside the
dependencies' builds, the installed config asks for exactly the enabled adapters' packages, both configurations'
target files and link commands name their own library, the MSVC runtime matches the
triplet, and the in-repo consumer builds and prints "package consumer OK" in Release and
Debug. An expected refusal must fail in vcpkg's planner, before any build.
Exits 0 only when every row passes.
"""

import functools
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PORT = REPO / "ports" / "activerecord"
WINDOWS = os.name == "nt"
VCPKG = REPO / "vcpkg" / ("vcpkg.exe" if WINDOWS else "vcpkg")
TOOLCHAIN = REPO / "vcpkg" / "scripts" / "buildsystems" / "vcpkg.cmake"

# feature -> (find_dependency arguments, exported link target), in src/CMakeLists.txt order
ADAPTERS = {
    "sqlite": ("unofficial-sqlite3 CONFIG", "unofficial::sqlite3::sqlite3"),
    "mysql": ("unofficial-libmysql CONFIG", "unofficial::libmysql::libmysql"),
    "postgresql": ("PostgreSQL", "PostgreSQL::PostgreSQL"),
    "mssql": (None, "odbc32"),
}

CORE_PROBE = """#include <activerecord/datetime.h>
#include <activerecord/model.h>
#include <iostream>
int main() {
	if (ar::datetime::parse("2024-06-15 14:30:00").year() != 2024) {
		return 1;
	}
	std::cout << "package consumer OK\\n";
	return 0;
}
"""

failures = []


# Warning diagnostics, not the word: an install path such as C:/ar-build/warning/port must not match
WARNING_RE = re.compile(r"\bwarning(\s*\(dev\))?(\s+[a-z]+\d+)?\s*(:|at\s)", re.IGNORECASE)
# vcpkg starts our build with "Building activerecord[features]:triplet@..." or, core only, "Building activerecord:..."
BUILDING_RE = re.compile(r"^Building activerecord[\[:]", re.MULTILINE)
# Each port's section of vcpkg's output starts with "Installing n/m <port>[features]:triplet@..."
INSTALLING_RE = re.compile(r"^Installing \d+/\d+ ([^\s\[:]+)")


def port_warnings(log):
    """Warning lines outside other ports' sections: a dependency's warnings are not ours to
    fix. The preamble, activerecord's own section and what follows it all count."""
    found = []
    port = None
    for line in log.splitlines():
        installing = INSTALLING_RE.match(line)
        if installing and port != "activerecord":
            port = installing.group(1)
        if port in (None, "activerecord") and WARNING_RE.search(line):
            found.append(line)
    return found


def fail(row, message):
    failures.append(f"{row}: {message}")
    print(f"FAIL {row}: {message}", flush=True)


def run(args, log=None, env=None, cwd=None):
    print("+", " ".join(str(a) for a in args), flush=True)
    result = subprocess.run([str(a) for a in args], cwd=cwd, env=env, text=True, errors="replace",
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if log:
        Path(log).write_text(result.stdout, encoding="utf-8")
    return result.returncode, result.stdout


def fresh(*dirs):
    for d in dirs:
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)


def local_overlay(work):
    overlay = work / "overlay"
    fresh(overlay)
    shutil.copytree(PORT, overlay / "activerecord")
    portfile = overlay / "activerecord" / "portfile.cmake"
    text = portfile.read_text(encoding="utf-8")
    if text.count("vcpkg_from_github(") != 1:
        sys.exit("FAIL: the portfile must have exactly one vcpkg_from_github(")
    source = REPO.as_posix()
    text = re.sub(r"vcpkg_from_github\([^)]*\)", f'set(SOURCE_PATH "{source}")', text)
    if "vcpkg_from_github(" in text or text.count("set(SOURCE_PATH ") != 1:
        sys.exit("FAIL: rewriting the fetch did not leave exactly one set(SOURCE_PATH)")
    portfile.write_text(text, encoding="utf-8")
    return overlay


def tag_overlay(work, corrupt=False):
    overlay = work / ("overlay-badhash" if corrupt else "overlay-tag")
    fresh(overlay)
    shutil.copytree(PORT, overlay / "activerecord")
    if corrupt:
        portfile = overlay / "activerecord" / "portfile.cmake"
        text = portfile.read_text(encoding="utf-8")
        text, n = re.subn(r"SHA512 ([0-9a-f])", lambda m: "SHA512 " + ("1" if m[1] == "0" else "0"), text)
        if n != 1:
            sys.exit("FAIL: no SHA512 to corrupt")
        portfile.write_text(text, encoding="utf-8")
    return overlay


def version():
    return json.loads((PORT / "vcpkg.json").read_text(encoding="utf-8"))["version"]


def build_env():
    """The environment for vcpkg and the consumer, so both build with the same compiler."""
    env = dict(os.environ)
    if not WINDOWS:
        env.setdefault("CC", "gcc-14")
        env.setdefault("CXX", "g++-14")
    return env


def vcpkg_install(row_dir, overlay, triplet, features, variant):
    env = build_env()
    if variant == "tag":
        env["VCPKG_DOWNLOADS"] = str(row_dir / "downloads")
    if WINDOWS:
        env["VCPKG_VISUAL_STUDIO_PATH"] = str(visual_studio())
    return run([VCPKG, "install", f"activerecord[{features}]", f"--triplet={triplet}", f"--vcpkg-root={VCPKG.parent}",
                f"--overlay-ports={overlay}", f"--x-install-root={row_dir / 'installed'}",
                f"--x-buildtrees-root={row_dir / 'buildtrees'}", f"--x-packages-root={row_dir / 'packages'}",
                "--binarysource=clear"], log=row_dir / "install.log", env=env, cwd=row_dir)


def cache_value(cache, name):
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(name + ":"):
            return line.split("=", 1)[1]
    return None


@functools.cache
def visual_studio():
    """The newest Visual Studio 2022 instance: vcpkg would otherwise build with the newest
    Visual Studio of any version, whose STL a VS 2022 consumer cannot link."""
    vswhere = Path(os.environ.get("ProgramFiles(x86)", "")) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    _, out = run([vswhere, "-version", "[17.0,18.0)", "-latest", "-requires",
                  "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"])
    if not out.strip():
        sys.exit("FAIL: Visual Studio 2022 with the C++ workload not found")
    return Path(out.strip().splitlines()[0])


@functools.cache
def dumpbin():
    found = sorted(glob.glob(str(visual_studio() / "VC/Tools/MSVC/*/bin/Hostx64/x64/dumpbin.exe")))
    if not found:
        sys.exit("FAIL: dumpbin.exe not found")
    return found[-1]


def check_runtime(row, binary, expected):
    """expected: LIBCMT / LIBCMTD / MSVCRT / MSVCRTD; the binary must name it and no other CRT."""
    _, out = run([dumpbin(), "/directives", binary])
    named = set(re.findall(r"/DEFAULTLIB:\"?(LIBCMTD?|MSVCRTD?)\"?", out, re.IGNORECASE))
    named = {n.upper() for n in named}
    if named != {expected}:
        fail(row, f"{Path(binary).name} names runtime {sorted(named) or 'none'}, expected {expected}")


def check_config(row, share, features):
    config = (share / "activerecord-config.cmake").read_text(encoding="utf-8")
    found = re.findall(r"^\s*find_dependency\((.*)\)\s*$", config, re.MULTILINE)
    expected = [ADAPTERS[f][0] for f in ADAPTERS if f in features and ADAPTERS[f][0]]
    if found != expected:
        fail(row, f"find_dependency {found}, expected {expected}")
    targets = (share / "activerecordTargets.cmake").read_text(encoding="utf-8")
    links = re.findall(r'INTERFACE_LINK_LIBRARIES "([^"]*)"', targets)
    found = re.findall(r"LINK_ONLY:([^>]+)>", links[0]) if links else []
    expected = [ADAPTERS[f][1] for f in ADAPTERS if f in features]
    if found != expected:
        fail(row, f"INTERFACE_LINK_LIBRARIES {found}, expected {expected}")


def library_names():
    if WINDOWS:
        return {"Release": "activerecord.lib", "Debug": "activerecordd.lib"}
    return {"Release": "libactiverecord.a", "Debug": "libactiverecordd.a"}


def check_target_files(row, share, prefix):
    for cfg, lib_dir in (("release", "lib"), ("debug", "debug/lib")):
        target_file = share / f"activerecordTargets-{cfg}.cmake"
        if not target_file.exists():
            fail(row, f"{target_file.name} missing")
            continue
        name = library_names()["Release" if cfg == "release" else "Debug"]
        if f'"${{_IMPORT_PREFIX}}/{lib_dir}/{name}"' not in target_file.read_text(encoding="utf-8"):
            fail(row, f"{target_file.name} does not point at {lib_dir}/{name}")
        if not (prefix / lib_dir / name).exists():
            fail(row, f"{lib_dir}/{name} not installed")


def link_inputs(build, cfg):
    """The consumer's link command for cfg, as text."""
    if WINDOWS:
        ns = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}
        project = ET.parse(build / "package_consumer.vcxproj").getroot()
        for group in project.findall("m:ItemDefinitionGroup", ns):
            if f"'{cfg}|x64'" in group.get("Condition", ""):
                deps = group.find("m:Link/m:AdditionalDependencies", ns)
                return deps.text if deps is not None else ""
        return ""
    _, out = run(["ninja", "-C", build / cfg, "-t", "commands", "package_consumer"])
    return out.strip().splitlines()[-1] if out.strip() else ""


def build_consumer(row, row_dir, triplet, prefix, source):
    names = library_names()
    common = [f"-DCMAKE_TOOLCHAIN_FILE={TOOLCHAIN}", f"-DVCPKG_TARGET_TRIPLET={triplet}",
              "-DVCPKG_MANIFEST_MODE=OFF", f"-DVCPKG_INSTALLED_DIR={row_dir / 'installed'}"]
    build = row_dir / "consumer"
    if WINDOWS:
        if triplet == "x64-windows":
            common.append("-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
        code, out = run(["cmake", "-S", source, "-B", build, "-G", "Visual Studio 17 2022", "-A", "x64",
                          f"-DCMAKE_GENERATOR_INSTANCE={visual_studio()}", *common])
        if code:
            return fail(row, f"consumer configure failed\n{out[-3000:]}")
    for cfg in ("Release", "Debug"):
        cfg_build = build if WINDOWS else build / cfg
        if not WINDOWS:
            code, out = run(["cmake", "-S", source, "-B", cfg_build, "-G", "Ninja", f"-DCMAKE_BUILD_TYPE={cfg}",
                             *common], env=build_env())
            if code:
                return fail(row, f"consumer configure {cfg} failed\n{out[-3000:]}")
        code, out = run(["cmake", "--build", cfg_build, "--config", cfg])
        if code:
            fail(row, f"consumer build {cfg} failed\n{out[-3000:]}")
            continue
        inputs = link_inputs(build, cfg).replace("\\", "/")
        own = f"{'debug/' if cfg == 'Debug' else ''}lib/{names[cfg]}"
        if f"/{triplet}/{own}" not in inputs:
            fail(row, f"{cfg} link command does not name {triplet}/{own}")
        if WINDOWS:
            obj = next(iter(glob.glob(str(build / "package_consumer.dir" / cfg / "*.obj"))), None)
            dynamic = triplet == "x64-windows"
            crt = ("MSVCRT" if dynamic else "LIBCMT") + ("D" if cfg == "Debug" else "")
            check_runtime(row, obj, crt)
            check_runtime(row, prefix / ("debug/lib" if cfg == "Debug" else "lib") / names[cfg], crt)
            exe = build / cfg / "package_consumer.exe"
        else:
            exe = cfg_build / "package_consumer"
        code, out = run([exe])
        if code or "package consumer OK" not in out:
            fail(row, f"consumer run {cfg} failed: {out.strip()}")


def run_row(work, overlay, variant, triplet, features, refusal=False):
    row = f"{variant} {triplet} [{features}]"
    print(f"\n=== {row}", flush=True)
    row_dir = work / f"{variant}-{triplet}-{features.replace(',', '-')}"
    fresh(row_dir)
    code, log = vcpkg_install(row_dir, overlay, triplet, features, variant)
    if refusal:
        refusal_text = f"activerecord[{features}] is only supported on 'windows', which does not match {triplet}"
        if code == 0 or refusal_text not in log or "Building " in log:
            fail(row, f"expected a planner refusal (exit {code})\n{log[-2000:]}")
        else:
            print(f"OK {row}: refused by vcpkg", flush=True)
        return
    warnings = port_warnings(log)
    if code == 0 and not BUILDING_RE.search(log):
        return fail(row, f"the log does not show the activerecord build\n{log[-3000:]}")
    if code or warnings:
        return fail(row, f"vcpkg install exit {code}, warnings {warnings}\n{log[-3000:]}")
    cache = row_dir / "buildtrees" / "activerecord" / f"{triplet}-rel" / "CMakeCache.txt"
    home = Path(cache_value(cache, "CMAKE_HOME_DIRECTORY") or "")
    if variant == "local" and home.resolve() != REPO:
        fail(row, f"built from {home}, not {REPO}")
    if variant == "tag":
        if f"/archive/v{version()}.tar.gz" not in log:
            fail(row, f"the log does not show the v{version()} archive download")
        if not home.resolve().is_relative_to((row_dir / "buildtrees" / "activerecord" / "src").resolve()):
            fail(row, f"built from {home}, not the downloaded archive")
    prefix = row_dir / "installed" / triplet
    share = prefix / "share" / "activerecord"
    check_config(row, share, features.split(","))
    check_target_files(row, share, prefix)
    source = REPO / "tests" / "package_consumer"
    if features == "core":
        source = row_dir / "probe"
        fresh(source)
        (source / "main.cpp").write_text(CORE_PROBE, encoding="utf-8")
        shutil.copy(REPO / "tests" / "package_consumer" / "CMakeLists.txt", source / "CMakeLists.txt")
    build_consumer(row, row_dir, triplet, prefix, source)
    if not any(f.startswith(row + ":") for f in failures):
        print(f"OK {row}", flush=True)


def hash_probe(work):
    row = "tag corrupted SHA512"
    print(f"\n=== {row}", flush=True)
    row_dir = work / "tag-badhash"
    fresh(row_dir)
    triplet = "x64-windows-static" if WINDOWS else "x64-linux"
    code, log = vcpkg_install(row_dir, tag_overlay(work, corrupt=True), triplet, "core", "tag")
    if code == 0 or "had an unexpected hash" not in log:
        fail(row, f"a corrupted SHA512 did not fail with a hash mismatch (exit {code})\n{log[-2000:]}")
    else:
        print(f"OK {row}: hash mismatch detected", flush=True)


def main():
    args = sys.argv[1:]
    if len(args) < 2 or args[0] not in ("local", "tag"):
        sys.exit(__doc__)
    variant, work = args[0], Path(args[1]).resolve()
    work.mkdir(parents=True, exist_ok=True)
    if variant == "local":
        overlay = local_overlay(work)
        if WINDOWS:
            rows = [("x64-windows-static", "sqlite"), ("x64-windows-static", "sqlite,mssql"),
                    ("x64-windows-static", "sqlite,mysql,postgresql"), ("x64-windows", "sqlite"),
                    ("x64-windows", "sqlite,mssql"), ("x64-windows", "sqlite,mysql,postgresql"),
                    ("x64-windows-static", "core")]
        else:
            rows = [("x64-linux", "sqlite"), ("x64-linux", "sqlite,mysql,postgresql")]
    else:
        overlay = tag_overlay(work)
        rows = ([("x64-windows-static", "sqlite,mysql,postgresql"), ("x64-windows", "sqlite,mysql,postgresql")]
                if WINDOWS else [("x64-linux", "sqlite")])
    for triplet, features in rows:
        run_row(work, overlay, variant, triplet, features)
    if variant == "local" and not WINDOWS:
        run_row(work, overlay, variant, "x64-linux", "mssql", refusal=True)
    if variant == "tag" and "--hash-probe" in args:
        hash_probe(work)
    if failures:
        print(f"\nFAILED: {len(failures)} problem(s)")
        for f in failures:
            print(" -", f.splitlines()[0])
        return 1
    print("\nOK: every row passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
