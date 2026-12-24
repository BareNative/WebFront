cmake_minimum_required(VERSION 3.31)
if(NOT ROOT OR NOT WORK_DIR)
    message(FATAL_ERROR "ROOT and WORK_DIR are required")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
# Each configuration runs without the variables that point pkg-config at a target, unless it sets them itself.
function(configure name directory expected)
    set(environment --unset=PKG_CONFIG_LIBDIR --unset=PKG_CONFIG_SYSROOT_DIR)
    if(ARGV3 MATCHES "^ENV:(.+)$")
        list(APPEND environment "${CMAKE_MATCH_1}")
        list(REMOVE_AT ARGN 0)
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${environment}
        "${CMAKE_COMMAND}" -S "${ROOT}/test/cmake/native-autodetect"
        -B "${WORK_DIR}/${directory}" "-DROOT=${ROOT}" ${ARGN}
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT status EQUAL 0 OR NOT "${output}${error}" MATCHES "${expected}")
        message(FATAL_ERROR "${name}: status ${status}\n${output}\n${error}")
    endif()
endfunction()

# All calls reuse real CMake caches, including -D overrides equal to the last detected value.
configure("initial automatic OFF" off "RESULT=OFF" -DPLATFORM=Linux -DPROBE=OFF)
configure("automatic OFF is probed again" off "RESULT=ON" -DPROBE=ON)
configure("explicit ON survives a missing dependency" off "RESULT=ON"
    -DPROBE=OFF -DWEBFRONT_EMBED_WEBKITGTK:BOOL=ON)
configure("explicit ON stays explicit" off "RESULT=ON" -DPROBE=OFF)
configure("remove the override to resume detection" off "RESULT=OFF" -UWEBFRONT_EMBED_WEBKITGTK)
configure("explicit OFF survives a newly available dependency" off "RESULT=OFF"
    -DPROBE=ON -DWEBFRONT_EMBED_WEBKITGTK:BOOL=OFF)
configure("explicit OFF stays explicit" off "RESULT=OFF" -DPROBE=ON)
configure("initial automatic ON" on "RESULT=ON" -DPLATFORM=Linux -DPROBE=ON)
configure("automatic ON is probed again" on "RESULT=OFF" -DPROBE=OFF)
configure("examples on an unsupported platform" unsupported "no native engine is registered for FreeBSD"
    -DPLATFORM=FreeBSD -DTEST_EXAMPLES=ON)
# Cross-compiling: a WebKitGTK that pkg-config finds on the build machine says nothing about the target.
configure("cross build without a sysroot for pkg-config" cross "RESULT=OFF" -DPLATFORM=Linux -DPROBE=ON -DCROSS=ON)
configure("cross build names the reason" cross-reason "pkg-config would describe the build machine"
    -DPLATFORM=Linux -DPROBE=ON -DCROSS=ON)
configure("cross build with pkg-config pointed at the packages of the target" cross-sysroot "RESULT=ON"
    "ENV:PKG_CONFIG_LIBDIR=/sysroot/usr/lib/pkgconfig" -DPLATFORM=Linux -DPROBE=ON -DCROSS=ON)
# The sysroot variable alone only prefixes the paths of a package found on the host: it does not redirect the search.
configure("cross build with a pkg-config sysroot directory alone" cross-sysroot-dir "RESULT=OFF"
    "ENV:PKG_CONFIG_SYSROOT_DIR=/sysroot" -DPLATFORM=Linux -DPROBE=ON -DCROSS=ON)
configure("cross build with a pkg-config of the target" cross-wrapper "RESULT=ON"
    -DPLATFORM=Linux -DPROBE=ON -DCROSS=ON -DPKG_CONFIG_EXECUTABLE=/usr/bin/aarch64-linux-gnu-pkg-config)
configure("cross build with the pkg-config of the host named explicitly" cross-host-pkg-config "RESULT=OFF"
    -DPLATFORM=Linux -DPROBE=ON -DCROSS=ON -DPKG_CONFIG_EXECUTABLE=/usr/bin/pkg-config)
configure("explicit ON wins when cross-compiling" cross-explicit "RESULT=ON"
    -DPLATFORM=Linux -DPROBE=OFF -DCROSS=ON -DWEBFRONT_EMBED_WEBKITGTK:BOOL=ON)
# Android is a Linux and iOS a Darwin for the compiler, never for the registry: no desktop engine is probed there.
configure("Android probes no desktop engine" android "RESULT=OFF" -DPLATFORM=Android -DPROBE=ON)
configure("iOS probes no desktop engine" ios "RESULT=OFF" -DPLATFORM=iOS -DPROBE=ON)
configure("examples name the missing Android frontend" android-examples "WebFront has no web view frontend for Android yet"
    -DPLATFORM=Android -DTEST_EXAMPLES=ON)
message(STATUS "Native detection preserves explicit options across configurations")
