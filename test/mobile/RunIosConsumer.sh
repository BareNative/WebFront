#!/bin/bash
# Builds the iOS consumer project from an installed WebFront (and checks the Swift Package written from the same installation), then runs
# it on a booted simulator. The consumer is built outside the repository: it sees only the installation (ADR-033).
#   RunIosConsumer.sh [simulator name or UDID, default: booted]
# Needs Xcode (DEVELOPER_DIR), CMake and Ninja, and network access for the first configure of the repository (pinned dependencies).
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
device=${1:-booted}
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../.." && pwd)
work=${WEBFRONT_CONSUMER_WORK:-$(mktemp -d)}
echo "work directory: $work"

# 1. The installation, made by a host build of the repository.
cmake -S "$repo" -B "$work/host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_BUILD_EXAMPLES=OFF >/dev/null
cmake --install "$work/host" --prefix "$work/prefix" --component WebFront >/dev/null

# 2. The consumer, built for the simulator from the installation only.
cmake -S "$here/consumer" -B "$work/consumer" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$work/prefix/share/cmake/WebFront/toolchains/ios.cmake" -DWebFront_DIR="$work/prefix/share/cmake/WebFront"
cmake --build "$work/consumer"

# 3. The Swift Package from the same installation: the manifest parses, its target builds for the simulator with SwiftPM, and so does
#    a target that depends on it and includes the headers.
cmake -DWEBFRONT_PREFIX="$work/prefix" -DWEBFRONT_SWIFT_PACKAGE_DIR="$work/WebFrontSwiftPackage" -P "$repo/cmake/packaging/swift/WebFrontSwiftPackage.cmake"
swift package --package-path "$work/WebFrontSwiftPackage" describe >/dev/null
sdk=$(xcrun --sdk iphonesimulator --show-sdk-path)
swift build --package-path "$work/WebFrontSwiftPackage" --sdk "$sdk" --triple arm64-apple-ios16.4-simulator >/dev/null
# A target that includes the headers through the package, as an application's own target does (the package's placeholder alone proves nothing).
cp -R "$here/swift-consumer" "$work/SwiftConsumer"
swift build --package-path "$work/SwiftConsumer" --sdk "$sdk" --triple arm64-apple-ios16.4-simulator >/dev/null

# 4. The application runs: its page calls the application and the application writes the answer.
app="$work/consumer/consumer.app"
id=org.webfront.tests.consumer
out=$(mktemp -d)
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
xcrun simctl install "$device" "$app"
SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$id" >/dev/null
for _ in $(seq 1 60); do [ -f "$out/consumer.txt" ] && break; sleep 1; done
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
[ "$(cat "$out/consumer.txt" 2>/dev/null)" = "consumer=42" ] || { echo "the consumer did not report consumer=42"; exit 1; }
[ -f "$app/PrivacyInfo.xcprivacy" ] || { echo "the privacy manifest is not in the bundle"; exit 1; }
echo "consumer=42 from an installed WebFront; a target of the Swift Package builds"
