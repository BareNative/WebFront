# Overlay port of the WebFront checkout it sits in (docs/DISTRIBUTION.md):
#   vcpkg install webfront --overlay-ports=<checkout>/cmake/packaging/vcpkg
# vcpkg's binary cache does not see changes of the checkout: use --binarysource=clear while changing WebFront.
# stdnet and stdexec are the revisions of cmake/WebFrontDependencies.cmake, verified by their archive digests.
set(VCPKG_BUILD_TYPE release)  # headers only

get_filename_component(SOURCE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
vcpkg_from_github(OUT_SOURCE_PATH STDNET_SOURCE_PATH
    REPO ambroise-leclerc/stdnet
    REF 8005774eabcba7e73188c02d2eeca2ff43c4ee3a
    SHA512 4d20abf76e63846058d306d7652139ddb00fe83c7582a0861b43fbd2939e21cfea65fa76d3da61c16545372720f29f7ade32072e6ec821784f5d83872e657429)
vcpkg_from_github(OUT_SOURCE_PATH STDEXEC_SOURCE_PATH
    REPO NVIDIA/stdexec
    REF 7df6de8eeec667c8adce66fa5a3e17cfd6849e48
    SHA512 a32aafdf0f1cd7ed24f5f1901386eb6ff2ece86deeddeda07b7a862ec329e01865916c57fd1e694b06d29dd164340b79920e4dadeca2181b324d7f64d4ab06d0)

vcpkg_cmake_configure(SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        "-DWEBFRONT_STDNET_SOURCE_DIR=${STDNET_SOURCE_PATH}"
        "-DWEBFRONT_STDEXEC_SOURCE_DIR=${STDEXEC_SOURCE_PATH}"
        -DWEBFRONT_SBOM_STDNET_REVISION=8005774eabcba7e73188c02d2eeca2ff43c4ee3a
        -DWEBFRONT_SBOM_STDEXEC_REVISION=7df6de8eeec667c8adce66fa5a3e17cfd6849e48
        -DWEBFRONT_AUTODETECT_NATIVE=OFF
        -DWEBFRONT_BUILD_EXAMPLES=OFF
        -DWEBFRONT_ENABLE_TESTING=OFF
        -DENABLE_CACHE=OFF
        -DCMAKE_CXX_SCAN_FOR_MODULES=OFF)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME WebFront CONFIG_PATH share/cmake/WebFront DO_NOT_DELETE_PARENT_CONFIG_PATH)
vcpkg_cmake_config_fixup(PACKAGE_NAME WebFrontBdd CONFIG_PATH lib/cmake/WebFrontBdd)
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/lib" "${CURRENT_PACKAGES_DIR}/debug" "${CURRENT_PACKAGES_DIR}/share/cmake"
    "${CURRENT_PACKAGES_DIR}/share/doc")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE" "${STDNET_SOURCE_PATH}/LICENSE" "${STDEXEC_SOURCE_PATH}/LICENSE.txt")
