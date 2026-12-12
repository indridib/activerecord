# The library has no export macros, so it is built static on every triplet.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO indridib/activerecord
    REF "v${VERSION}"
    SHA512 c9a342f1ac2d8683a1c884c1dceef0f9dc94098904748a9870d58f3a85e986636644eec249bef1c715f62eceab6c85f467dcfbe02dcdef2246aa761fa91b30b5
    HEAD_REF main
)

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
