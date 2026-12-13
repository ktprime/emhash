# Overlay/template port, not yet submitted upstream. The version comes from
# scripts/vcpkg/vcpkg.json (kept in sync with the root VERSION file by
# scripts/check_version.py), and the sha512 below is a placeholder that must be
# replaced with the real release tarball hash before the port can be used.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO ktprime/emhash
    REF "v${VERSION}"
    # SHA512 must be updated after each release:
    #   vcpkg install emhash && vcpkg hash --algorithm SHA512 <tarball>
    # To compute: curl -sL https://github.com/ktprime/emhash/archive/refs/tags/v${VERSION}.tar.gz | sha512sum
    SHA512 00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000
    # NOTE: The SHA512 above is a placeholder. Before submitting to vcpkg:
    # 1. Create a release tag (e.g. v1.2.3)
    # 2. Download the release tarball
    # 3. Compute SHA512: sha512sum emhash-1.2.3.tar.gz
    # 4. Replace the placeholder hash above
    # 5. Test: vcpkg install emhash
    HEAD_REF main
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DWITH_BENCHMARKS=OFF
        -DWITH_EXAMPLES=OFF
        -DWITH_TESTS=OFF
)

vcpkg_cmake_install()

vcpkg_cmake_config_fixup(PACKAGE_NAME emhash CONFIG_PATH lib/cmake/emhash)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/lib")
if(EXISTS "${CURRENT_PACKAGES_DIR}/lib64")
    file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/lib64")
endif()

file(INSTALL "${SOURCE_PATH}/LICENSE" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}" RENAME copyright)

# Report the real package version in the installed copy of the manifest. The
# source template uses @EMHASH_VERSION@; configure_file(@ONLY) substitutes it.
file(READ "${SOURCE_PATH}/VERSION" EMHASH_VERSION)
string(STRIP "${EMHASH_VERSION}" EMHASH_VERSION)
configure_file("${CMAKE_CURRENT_LIST_DIR}/vcpkg.json.in" "${CURRENT_PACKAGES_DIR}/share/${PORT}/vcpkg.json" @ONLY)
