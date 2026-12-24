# Example toolchain file: Linux riscv64 built on another machine with the GNU cross compilers of the distribution
# (g++-riscv64-linux-gnu on Debian and Ubuntu). Copy it and adapt the versions and paths; docs/CROSS_COMPILING.md.
#
#   cmake -S test/mobile -B build-riscv64 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/linux-riscv64.cmake
#
# It names no sysroot: the cross compiler's own libraries are enough for the library and the unit tests, not for a native
# window. cmake/toolchains/linux-aarch64.cmake shows how to add one.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR riscv64)

set(CMAKE_C_COMPILER riscv64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER riscv64-linux-gnu-g++)

# Programs run on the build machine; headers, libraries and packages come from the target.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# With an emulator, the tests of the target run from the build machine:
#   -DCMAKE_CROSSCOMPILING_EMULATOR="qemu-riscv64;-L;/usr/riscv64-linux-gnu"
