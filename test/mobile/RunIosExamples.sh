#!/bin/bash
# Builds the iOS examples of examples/ios for the simulator and runs Hello World on it: its page calls the application, which writes the
# answer to a file. The Game of Life is built too when LIFE_ASSETS names the LifeUI.hpp that `wf embed` generated (README walkthrough).
#   RunIosExamples.sh <build directory> [simulator name or UDID, default: booted]
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
build=$1
device=${2:-booted}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
life=()
[ -n "${LIFE_ASSETS:-}" ] && life=(-DWEBFRONT_LIFE_ASSETS="$LIFE_ASSETS")
cmake -S "$repo/examples/ios" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$repo/cmake/toolchains/ios.cmake" ${life[@]+"${life[@]}"}
cmake --build "$build"
[ -z "${LIFE_ASSETS:-}" ] || [ -d "$build/WebFrontLifeIos.app" ] || { echo "WebFrontLifeIos was not built"; exit 1; }

app="$build/WebFrontHelloIos.app"
id=org.webfront.examples.hello
out=$(mktemp -d)
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
xcrun simctl install "$device" "$app"
SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$id" >/dev/null
for _ in $(seq 1 60); do [ -f "$out/consumer.txt" ] && break; sleep 1; done
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
[ "$(cat "$out/consumer.txt" 2>/dev/null)" = "consumer=42" ] || { echo "Hello World did not report consumer=42"; exit 1; }
echo "iOS examples: Hello World answered 2 x 21 = 42 through the page and the bridge"
