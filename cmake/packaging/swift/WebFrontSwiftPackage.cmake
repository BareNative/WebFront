# Writes the Swift Package of an installed WebFront (ADR-033, docs/IOS.md): a directory a Swift or Xcode project adds as a
# local package. The package holds the installed headers (with the pinned stdnet and stdexec) and a manifest; it holds no
# compiled code, and no network access is needed to use it. A SwiftPM target cannot pass its definitions on: the application's target
# sets STDNET_USE_STDEXEC=1, WEBFRONT_EMBED_UIKIT, -fblocks and C++23 itself (docs/DISTRIBUTION.md).
#
#   cmake --install build --prefix <prefix> --component WebFront
#   cmake -DWEBFRONT_PREFIX=<prefix> -DWEBFRONT_SWIFT_PACKAGE_DIR=<directory> [-DWEBFRONT_IOS_DEPLOYMENT=16.4] \
#         -P cmake/packaging/swift/WebFrontSwiftPackage.cmake
cmake_minimum_required(VERSION 3.31)
if(NOT WEBFRONT_PREFIX OR NOT WEBFRONT_SWIFT_PACKAGE_DIR)
    message(FATAL_ERROR "usage: cmake -DWEBFRONT_PREFIX=<install prefix> -DWEBFRONT_SWIFT_PACKAGE_DIR=<directory> -P WebFrontSwiftPackage.cmake")
endif()
if(NOT EXISTS "${WEBFRONT_PREFIX}/include/webfront/WebFront.hpp")
    message(FATAL_ERROR "${WEBFRONT_PREFIX} holds no installed WebFront (include/webfront/WebFront.hpp)")
endif()
if(NOT WEBFRONT_IOS_DEPLOYMENT)
    set(WEBFRONT_IOS_DEPLOYMENT 16.4)
endif()
# The directory is emptied: never one that holds, or lies inside, the installation it is written from.
file(REAL_PATH "${WEBFRONT_PREFIX}" _prefix)
get_filename_component(_output "${WEBFRONT_SWIFT_PACKAGE_DIR}" ABSOLUTE)
foreach(_pair "${_prefix}|${_output}" "${_output}|${_prefix}")
    string(REPLACE "|" ";" _pair "${_pair}")
    list(GET _pair 0 _outer)
    list(GET _pair 1 _inner)
    cmake_path(IS_PREFIX _outer "${_inner}" NORMALIZE _overlaps)
    if(_overlaps)
        message(FATAL_ERROR "WEBFRONT_SWIFT_PACKAGE_DIR (${_output}) and WEBFRONT_PREFIX (${_prefix}) overlap: choose a directory of its own")
    endif()
endforeach()
file(REMOVE_RECURSE "${WEBFRONT_SWIFT_PACKAGE_DIR}")
file(MAKE_DIRECTORY "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront")
file(COPY "${WEBFRONT_PREFIX}/include" DESTINATION "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront")
# A consumer sees only the public headers path of a package: stdnet and stdexec, which the installation keeps apart, join it so that
# <stdnet/...> and <stdexec/...> resolve in the application's own target.
set(_public "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront/include")
foreach(_dependency stdnet stdexec)
    if(EXISTS "${_public}/webfront-deps/${_dependency}")
        file(COPY "${_public}/webfront-deps/${_dependency}/" DESTINATION "${_public}")
    endif()
endforeach()
file(REMOVE_RECURSE "${_public}/webfront-deps")
file(GLOB _licenses "${WEBFRONT_PREFIX}/share/licenses/WebFront/*")
if(_licenses)
    file(COPY ${_licenses} DESTINATION "${WEBFRONT_SWIFT_PACKAGE_DIR}/Licenses")
endif()
configure_file("${CMAKE_CURRENT_LIST_DIR}/Package.swift.in" "${WEBFRONT_SWIFT_PACKAGE_DIR}/Package.swift" @ONLY)
# SwiftPM builds a C-family target only when it holds a source file.
file(WRITE "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront/WebFront.cpp"
    "// A Swift Package target needs a source file; WebFront is header-only (ADR-033).\n#include <webfront/WebFront.hpp>\n")
message(STATUS "Swift Package written to ${WEBFRONT_SWIFT_PACKAGE_DIR}")
