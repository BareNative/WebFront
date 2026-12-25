#!/bin/bash
# Builds the iOS examples of examples/ios for the simulator and runs them: each page calls its application, which writes the answer to a
# file. The Game of Life is there when LIFE_ASSETS names the LifeUI.hpp that `wf embed` generated (README walkthrough).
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

# answer <application> <identifier> <file it writes>: starts it on the simulator and prints what it wrote, or nothing after a minute.
answer() {
    local out
    out=$(mktemp -d)
    xcrun simctl terminate "$device" "$2" >/dev/null 2>&1 || true
    xcrun simctl install "$device" "$build/$1.app" >&2
    SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$2" >/dev/null
    for _ in $(seq 1 60); do [ -s "$out/$3" ] && break; sleep 1; done
    xcrun simctl terminate "$device" "$2" >/dev/null 2>&1 || true
    cat "$out/$3" 2>/dev/null || true
    rm -rf "$out"
}

hello=$(answer WebFrontHelloIos org.webfront.examples.hello consumer.txt)
[ "$hello" = "consumer=42" ] || { echo "Hello World reported '$hello', expected consumer=42"; exit 1; }
echo "iOS examples: Hello World answered 2 x 21 = 42 through the page and the bridge"

if [ -n "${LIFE_ASSETS:-}" ]; then
    result=$(answer WebFrontLifeIos org.webfront.examples.life life.txt)
    # The page shows the first generation, with as many living cells as the application computed.
    if [[ ! "$result" =~ ^generation=1\ shown=([1-9][0-9]*)\ computed=([0-9]+)$ ]] || [ "${BASH_REMATCH[1]}" != "${BASH_REMATCH[2]}" ]; then
        echo "the Game of Life reported '$result', expected its first generation"
        exit 1
    fi
    echo "iOS examples: the Game of Life showed the generation that life.step computed (${BASH_REMATCH[1]} living cells)"
fi
