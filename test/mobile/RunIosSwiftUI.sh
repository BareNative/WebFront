#!/bin/bash
# Builds a SwiftUI application around a WebFront page (test/mobile/swiftui) and runs it on a booted simulator: SwiftUI hides the view and
# shows it again, and the page must still be the same one, its state and its connection included (docs/IOS.md, SwiftUI).
#   RunIosSwiftUI.sh <build directory of test/mobile> [simulator name or UDID, default: booted]
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
build=$1
device=${2:-booted}
here=$(cd "$(dirname "$0")" && pwd)
app="$build/WebFrontSwiftUI.app"
id=org.webfront.tests.swiftui

rm -rf "$app"
mkdir -p "$app"
architecture=$(xcrun lipo -archs "$build/libwebfront_swiftui_host.a")  # the one the project was configured for
# What Xcode does for a target with a bridging header, linked with the C++ of the application.
xcrun --sdk iphonesimulator swiftc -parse-as-library -O -target "$architecture-apple-ios16.4-simulator" \
    -import-objc-header "$here/swiftui/Host.h" "$here/swiftui/App.swift" "$build/libwebfront_swiftui_host.a" \
    -lc++ -framework UIKit -framework WebKit -framework Foundation -o "$app/WebFrontSwiftUI"
cp "$here/swiftui/index.html" "$here/swiftui/index.mjs" "$app/"
# No scene delegate: SwiftUI makes the scene of its WindowGroup.
cat > "$app/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>$id</string>
<key>CFBundleExecutable</key><string>WebFrontSwiftUI</string>
<key>CFBundleName</key><string>WebFrontSwiftUI</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
<key>CFBundleVersion</key><string>1</string>
<key>MinimumOSVersion</key><string>16.4</string>
<key>UILaunchScreen</key><dict/>
</dict></plist>
PLIST
codesign --force --sign - "$app"

out=$(mktemp -d)
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
xcrun simctl install "$device" "$app"
SIMCTL_CHILD_WEBFRONT_TEST_OUT=$out xcrun simctl launch "$device" "$id" >/dev/null
for _ in $(seq 1 60); do [ -s "$out/swiftui.txt" ] && break; sleep 1; done
xcrun simctl terminate "$device" "$id" 2>/dev/null || true
result=$(cat "$out/swiftui.txt" 2>/dev/null || true)
[ "$result" = "twice=42 again=1 pages=1 appeared=2 removed=1" ] || { echo "the SwiftUI application reported '$result'"; exit 1; }
echo "SwiftUI: the page answered, and stayed the same one while SwiftUI removed its view and put it back"
