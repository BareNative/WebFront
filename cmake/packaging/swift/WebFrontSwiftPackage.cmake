# Writes the Swift Package of an installed WebFront (ADR-033, docs/IOS.md): a directory a Swift or Xcode project adds as a
# local package. The package holds the installed headers (with the pinned stdnet and stdexec) and a manifest; it holds no
# compiled code, and no network access is needed to use it.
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
file(REMOVE_RECURSE "${WEBFRONT_SWIFT_PACKAGE_DIR}")
file(MAKE_DIRECTORY "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront")
file(COPY "${WEBFRONT_PREFIX}/include" DESTINATION "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront")
file(GLOB _licenses "${WEBFRONT_PREFIX}/share/licenses/WebFront/*")
if(_licenses)
    file(COPY ${_licenses} DESTINATION "${WEBFRONT_SWIFT_PACKAGE_DIR}/Licenses")
endif()
configure_file("${CMAKE_CURRENT_LIST_DIR}/Package.swift.in" "${WEBFRONT_SWIFT_PACKAGE_DIR}/Package.swift" @ONLY)
# SwiftPM builds a C-family target only when it holds a source file.
file(WRITE "${WEBFRONT_SWIFT_PACKAGE_DIR}/Sources/WebFront/WebFront.cpp"
    "// A Swift Package target needs a source file; WebFront is header-only (ADR-033).\n#include <webfront/WebFront.hpp>\n")
message(STATUS "Swift Package written to ${WEBFRONT_SWIFT_PACKAGE_DIR}")
