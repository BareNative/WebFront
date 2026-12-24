# Example toolchain file: Linux aarch64 built on another machine with the GNU cross compilers of the distribution
# (g++-aarch64-linux-gnu on Debian and Ubuntu). Copy it and adapt the versions and paths; docs/CROSS_COMPILING.md.
#
#   cmake -S . -B build-aarch64 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-aarch64.cmake \
#         -DWEBFRONT_SYSROOT=/path/to/sysroot
#
# WEBFRONT_SYSROOT is optional: without it the cross compiler's own libraries are used, which is enough for the library,
# the system browser frontend and the unit tests, not for a native window.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

# try_compile() projects configured from this file must see the same sysroot.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES WEBFRONT_SYSROOT)

if(WEBFRONT_SYSROOT)
    set(CMAKE_SYSROOT "${WEBFRONT_SYSROOT}")
    set(CMAKE_FIND_ROOT_PATH "${WEBFRONT_SYSROOT}")
    # pkg-config must answer for the target: PKG_CONFIG_LIBDIR replaces the directories of the build machine, and the
    # sysroot prefixes the paths it returns. Without PKG_CONFIG_LIBDIR, WebFront leaves the native window off rather
    # than trust a WebKitGTK found on the build machine.
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${WEBFRONT_SYSROOT}")
    set(ENV{PKG_CONFIG_LIBDIR}
        "${WEBFRONT_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${WEBFRONT_SYSROOT}/usr/lib/pkgconfig:${WEBFRONT_SYSROOT}/usr/share/pkgconfig")
endif()

# Programs run on the build machine; headers, libraries and packages come from the target.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# With an emulator, the tests of the target run from the build machine:
#   -DCMAKE_CROSSCOMPILING_EMULATOR="qemu-aarch64;-L;/usr/aarch64-linux-gnu"
