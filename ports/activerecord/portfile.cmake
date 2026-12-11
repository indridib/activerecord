# The library has no export macros, so it is built static on every triplet.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO indridib/activerecord
    REF "v${VERSION}"
    SHA512 0229310e269ee56267428139d3c16826f3d2f4c03ba483a54b79cf0399dd536e88a1793f52643eda4da7c212db4873eeead93d3b321ddaac5e94a07f995bdb53
    HEAD_REF main
)

# The 0.10.0 sources force the static runtime; let the triplet choose it. Remove at the next version bump.
set(ar_forced_crt [[
  # Enforce static runtime (/MT, /MTd) for all targets on Windows.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
]])
file(READ "${SOURCE_PATH}/CMakeLists.txt" ar_cmakelists)
string(FIND "${ar_cmakelists}" "${ar_forced_crt}" ar_forced_crt_at)
if(NOT ar_forced_crt_at EQUAL -1)
    vcpkg_replace_string("${SOURCE_PATH}/CMakeLists.txt" "${ar_forced_crt}" "")
endif()

vcpkg_check_features(OUT_FEATURE_OPTIONS FEATURE_OPTIONS
    FEATURES
        sqlite     AR_SQLITE
        mysql      AR_MYSQL
        postgresql AR_POSTGRES
        mssql      AR_MSSQL
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        ${FEATURE_OPTIONS}
        -DAR_BUILD_TESTS=OFF
        -DAR_BUILD_EXAMPLES=OFF
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/activerecord)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
