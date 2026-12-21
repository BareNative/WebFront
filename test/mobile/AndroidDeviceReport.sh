#!/bin/bash
# Writes what a qualification of a device publishes (#1088, docs/PROJECT_STATUS.md): the device, its Android, its web engine and its ABIs.
#   AndroidDeviceReport.sh [adb serial]
# Prints a Markdown block on the standard output; it changes nothing on the device.
set -uo pipefail
adb=${ADB:-adb}
[ -n "${1:-}" ] && adb="$adb -s $1"
prop() { $adb shell getprop "$1" </dev/null 2>/dev/null | tr -d '\r'; }
state=$($adb get-state 2>&1 </dev/null | tr -d '\r')
[ "$state" = device ] || { echo "no device ready ($state)" >&2; exit 1; }

webview=$($adb shell dumpsys webviewupdate </dev/null 2>/dev/null | tr -d '\r' \
          | sed -n 's/.*Current WebView package (name, version): (\([^,]*\), \([^)]*\)).*/\1 \2/p' | head -1)
[ -n "$webview" ] || webview="not reported by dumpsys webviewupdate"
physical=$($adb shell getprop ro.kernel.qemu </dev/null | tr -d '\r')
kind=device
[ "$physical" = 1 ] && kind=emulator
size=$($adb shell wm size </dev/null | tr -d '\r' | grep -o '[0-9]*x[0-9]*' | tail -1)
density=$($adb shell wm density </dev/null | tr -d '\r' | grep -o '[0-9]*' | tail -1)

cat <<REPORT
- Kind: $kind
- Model: $(prop ro.product.manufacturer) $(prop ro.product.model) ($(prop ro.product.device))
- Android: $(prop ro.build.version.release), API $(prop ro.build.version.sdk), security patch $(prop ro.build.version.security_patch)
- Build: $(prop ro.build.fingerprint)
- ABIs: $(prop ro.product.cpu.abilist)
- Web engine: $webview
- Screen: ${size:-unknown} at ${density:-unknown} dpi
- Date: $(date -u +%Y-%m-%d)
REPORT
