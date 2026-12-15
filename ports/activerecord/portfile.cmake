# The library has no export macros, so it is built static on every triplet.
vcpkg_check_linkage(ONLY_STATIC_LIBRARY)

vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO indridib/activerecord
    REF "v${VERSION}"
    SHA512 77c316d866e88de860cecea6ac31c9e7cb05926814122789cf4fbca985efdc930a3373ac0ee743d17b23bb9497ffc7abbd1fa2437eaf8356f67548a257dea0fb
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
