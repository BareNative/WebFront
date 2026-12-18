# Toolchain file: iOS and iPadOS with Xcode's AppleClang, for the simulator or for a device (docs/CROSS_COMPILING.md).
#
#   cmake -S . -B build-ios-sim -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake
#   cmake -S . -B build-ios-device -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/ios.cmake -DWEBFRONT_IOS_PLATFORM=device
#
# WEBFRONT_IOS_PLATFORM       simulator (default) or device.
# WEBFRONT_IOS_DEPLOYMENT     the minimum iOS and iPadOS version of the build (default: the one ADR-022 qualifies).
# WEBFRONT_IOS_ARCHITECTURES  arm64 by default; x86_64 is the architecture of the simulator on an Intel Mac.
#
# Xcode must be installed (xcode-select -s /Applications/Xcode.app, or DEVELOPER_DIR). The Command Line Tools have no iOS SDK.
if(NOT WEBFRONT_IOS_PLATFORM)
    set(WEBFRONT_IOS_PLATFORM simulator)
endif()
if(NOT WEBFRONT_IOS_DEPLOYMENT)
    set(WEBFRONT_IOS_DEPLOYMENT 16.4)
endif()
if(NOT WEBFRONT_IOS_ARCHITECTURES)
    set(WEBFRONT_IOS_ARCHITECTURES arm64)
endif()

set(CMAKE_SYSTEM_NAME iOS)
if(WEBFRONT_IOS_PLATFORM STREQUAL "device")
    set(CMAKE_OSX_SYSROOT iphoneos)
elseif(WEBFRONT_IOS_PLATFORM STREQUAL "simulator")
    set(CMAKE_OSX_SYSROOT iphonesimulator)
else()
    message(FATAL_ERROR "WEBFRONT_IOS_PLATFORM is 'simulator' or 'device', not '${WEBFRONT_IOS_PLATFORM}'")
endif()
set(CMAKE_OSX_DEPLOYMENT_TARGET "${WEBFRONT_IOS_DEPLOYMENT}" CACHE STRING "Minimum iOS version")
set(CMAKE_OSX_ARCHITECTURES "${WEBFRONT_IOS_ARCHITECTURES}" CACHE STRING "iOS architectures")

# try_compile() projects configured from this file link a command line program, which an iOS application is not.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES WEBFRONT_IOS_PLATFORM WEBFRONT_IOS_DEPLOYMENT WEBFRONT_IOS_ARCHITECTURES)
