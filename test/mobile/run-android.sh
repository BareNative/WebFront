#!/bin/bash
# Runs the mobile unit tests on the connected emulator or device (docs/CROSS_COMPILING.md):
#   cmake -S test/mobile -B build-android -G Ninja -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake \
#         -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-28 -DCMAKE_BUILD_TYPE=Release \
#         -DWEBFRONT_MOBILE_SOURCE_DIR=/data/local/tmp/webfront-src
#   cmake --build build-android --parallel 6
#   test/mobile/run-android.sh build-android/webfront_mobile_tests [filter...]
# The status is that of the tests. The scenarios that read the repository's files find the copy this script pushes.
set -euo pipefail
adb=${ADB:-adb}
binary=$1; shift
root=$(cd "$(dirname "$0")/../.." && pwd)
device=/data/local/tmp/webfront-src
$adb shell "rm -rf $device && mkdir -p $device/test/web/fixtures"
$adb push "$root/js" "$device/js" >/dev/null
$adb push "$root/test/web/fixtures/tls" "$device/test/web/fixtures/tls" >/dev/null
$adb push "$binary" /data/local/tmp/webfront_mobile_tests >/dev/null
arguments=$([ $# -eq 0 ] || printf ' %q' "$@")  # each argument keeps its boundaries through the device's shell
$adb shell "chmod +x /data/local/tmp/webfront_mobile_tests && cd /data/local/tmp && ./webfront_mobile_tests$arguments; echo exit-status=\$?" | tee /dev/stderr | tail -1 | grep -q "exit-status=0"
