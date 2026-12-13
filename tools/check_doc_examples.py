#!/usr/bin/env python3
"""Compile every C++ example in README.md and docs/, and every public header on its own (hardening check 10).

Usage: check_doc_examples.py BUILD_DIR [--compiler clang++] [--jobs N]

BUILD_DIR is a configured build with compile_commands.json (check 4's build). Only its -I, -isystem and -D flags
are used, so the examples see the same headers as the library.

Each ```cpp block is compiled with -fsyntax-only in one of three modes, chosen by an HTML comment on the line
right before the fence:
  (no marker)                         the body of a function, after tools/doc_prelude.h (includes, sample models)
  <!-- doc-example: file -->          a whole translation unit, without the prelude
  <!-- doc-example: skip — reason --> not compiled; the reason is required

Exits 1 if a block or header does not compile, a marker is unknown, malformed, duplicated or not followed by a
```cpp fence, or nothing was compiled.
"""

import argparse
import json
import os
import re
import shlex
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PRELUDE = ROOT / "tools" / "doc_prelude.h"
MARKER_START = "<!-- doc-example"
MARKER = re.compile(r"^<!-- doc-example: (file|skip — (\S.*?)) -->$")
FENCE = re.compile(r"^(`{3,}|~{3,})\s*([\w+-]*)")


@dataclass
class Block:
    path: Path
    line: int  # line of the opening fence, 1-based
    mode: str  # "fragment", "file" or "skip"
    reason: str
    code: str


def is_closing(line, opening):
    """A closing fence: only the opening's character, at least as many, then whitespace."""
    text = line.strip()
    return len(text) >= len(opening) and text == opening[0] * len(text)


def markdown_files():
    return [ROOT / "README.md"] + sorted((ROOT / "docs").rglob("*.md"))


def parse(path, errors):
    """Returns the cpp blocks of one Markdown file; appends marker errors."""
    blocks = []
    lines = path.read_text(encoding="utf-8").splitlines()
    rel = path.relative_to(ROOT)
    pending = None  # (line number, mode, reason) of a marker waiting for its fence
    i = 0
    while i < len(lines):
        text = lines[i].strip()
        if text.startswith(MARKER_START):
            match = MARKER.match(text)
            if not match:
                errors.append(f"{rel}:{i + 1}: malformed or unknown marker: {text}")
            elif pending:
                errors.append(f"{rel}:{i + 1}: second marker; the one on line {pending[0]} has no fence")
            else:
                mode = "file" if match.group(1) == "file" else "skip"
                pending = (i + 1, mode, match.group(2) or "")
            i += 1
            continue
        fence = FENCE.match(text)
        if not fence:
            if pending:
                errors.append(f"{rel}:{pending[0]}: marker is not followed by a ```cpp fence")
                pending = None
            i += 1
            continue
        opening, language = fence.group(1), fence.group(2)
        start = i
        body = []
        i += 1
        while i < len(lines) and not is_closing(lines[i], opening):
            body.append(lines[i])
            i += 1
        if i == len(lines):
            errors.append(f"{rel}:{start + 1}: fence is never closed")
        i += 1  # closing fence
        if language == "cpp":
            mode, reason = (pending[1], pending[2]) if pending else ("fragment", "")
            blocks.append(Block(path, start + 1, mode, reason, "\n".join(body) + "\n"))
        elif pending:
            errors.append(f"{rel}:{pending[0]}: marker is followed by a ```{language} fence, not ```cpp")
        pending = None
    if pending:
        errors.append(f"{rel}:{pending[0]}: marker at the end of the file")
    return blocks


def include_flags(build_dir):
    """-I, -isystem and -D flags of a library source in compile_commands.json, with absolute paths."""
    database = json.loads((Path(build_dir) / "compile_commands.json").read_text(encoding="utf-8"))
    library = [e for e in database if Path(e["file"]).resolve().is_relative_to(ROOT / "src")]
    if not library:
        sys.exit(f"{build_dir}/compile_commands.json has no entry for a file under src/")
    entry = library[0]
    args = entry.get("arguments") or shlex.split(entry["command"])
    directory = Path(entry["directory"])
    flags = []
    i = 0
    while i < len(args):
        arg = args[i]
        for prefix in ("-isystem", "-I"):
            if arg.startswith(prefix):
                value = arg[len(prefix):] or (args[i + 1] if i + 1 < len(args) else "")
                if not arg[len(prefix):]:
                    i += 1
                flags += [prefix, str((directory / value).resolve())]
                break
        else:
            if arg.startswith("-D"):
                flags.append(arg if len(arg) > 2 else arg + args[i + 1])
                i += 1 if len(arg) == 2 else 0
        i += 1
    return flags


def source_for(block):
    rel = block.path.relative_to(ROOT).as_posix()
    line = f'#line {block.line + 1} "{rel}"\n'
    if block.mode == "file":
        return line + block.code
    return f'#include "{PRELUDE.as_posix()}"\nvoid doc_example() {{\n{line}{block.code}}}\n'


def compile_source(compiler, flags, source, workdir, name):
    path = Path(workdir) / name
    path.write_text(source, encoding="utf-8")
    result = subprocess.run([compiler, "-std=c++23", "-fsyntax-only", *flags, str(path)],
                            capture_output=True, text=True, check=False)
    return result.returncode == 0, result.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("build_dir")
    parser.add_argument("--compiler", default="clang++")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    options = parser.parse_args()

    errors = []
    blocks = [block for path in markdown_files() for block in parse(path, errors)]
    flags = include_flags(options.build_dir)
    headers = sorted((ROOT / "include" / "activerecord").rglob("*.h"))

    jobs = []  # (label, source)
    for block in blocks:
        if block.mode != "skip":
            jobs.append((f"{block.path.relative_to(ROOT).as_posix()}:{block.line}", source_for(block)))
    compiled_blocks = len(jobs)
    for header in headers:
        include = header.relative_to(ROOT / "include").as_posix()
        jobs.append((f"header {include}", f"#include <{include}>\n"))

    with tempfile.TemporaryDirectory() as workdir, ThreadPoolExecutor(options.jobs) as pool:
        results = list(pool.map(
            lambda job: compile_source(options.compiler, flags, job[1][1], workdir, f"example_{job[0]}.cpp"),
            enumerate(jobs)))
    for (label, _), (ok, stderr) in zip(jobs, results):
        if not ok:
            errors.append(f"{label}: does not compile\n{stderr}")

    skipped = [block for block in blocks if block.mode == "skip"]
    files = sum(1 for block in blocks if block.mode == "file")
    print(f"{len(blocks)} cpp blocks: {compiled_blocks - files} fragments and {files} files compiled, "
          f"{len(skipped)} skipped; {len(headers)} headers compiled alone")
    for block in skipped:
        print(f"  skip {block.path.relative_to(ROOT).as_posix()}:{block.line}: {block.reason}")
    if compiled_blocks == 0:
        errors.append("no cpp block was compiled")
    for error in errors:
        print(f"ERROR {error}", file=sys.stderr)
    print("FAILED" if errors else "OK")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
