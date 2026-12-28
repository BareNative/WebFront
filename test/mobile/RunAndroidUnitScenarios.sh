#!/bin/bash
# Runs the unit scenarios of webfront_mobile_tests on the connected emulator or device, each in a process of its own as CTest does on
# a desktop (and RunUnitScenarios.sh does on the iOS simulator): the scenarios share the static state of the mock sockets, and
# several of them assume to be alone in their process. A failing scenario is reported, never retried.
#   RunAndroidUnitScenarios.sh <webfront_mobile_tests> [adb serial]
# The binary is built with -DWEBFRONT_MOBILE_SOURCE_DIR=/data/local/tmp/webfront-src (docs/CROSS_COMPILING.md).
set -uo pipefail
binary=$1
adb=${ADB:-adb}
[ -n "${2:-}" ] && adb="$adb -s $2"
root=$(cd "$(dirname "$0")/../.." && pwd)
source=/data/local/tmp/webfront-src
$adb shell "rm -rf $source && mkdir -p $source/test/web/fixtures" || exit 1
$adb push "$root/js" "$source/js" >/dev/null || exit 1
$adb push "$root/test/web/fixtures/tls" "$source/test/web/fixtures/tls" >/dev/null || exit 1
$adb push "$binary" /data/local/tmp/webfront_mobile_tests >/dev/null || exit 1
$adb shell chmod +x /data/local/tmp/webfront_mobile_tests
list=$(mktemp)
errors=$(mktemp)
trap 'rm -f "$list" "$errors"' EXIT
$adb shell "cd /data/local/tmp && ./webfront_mobile_tests --list" 2>"$errors" </dev/null | tr -d '\r' >"$list"
listed=${PIPESTATUS[0]}
if [ "$listed" -ne 0 ] || [ ! -s "$list" ]; then
    echo "the scenarios cannot be listed: status $listed, $(wc -l <"$list") titles"
    cat "$errors"
    $adb devices
    exit 1
fi
total=0
failed=0
while IFS= read -r title; do
    [ -n "$title" ] || continue
    total=$((total + 1))
    quoted=$(printf '%q' "$title")
    output=$($adb shell "cd /data/local/tmp && ./webfront_mobile_tests --exact $quoted; echo exit-status=\$?" </dev/null 2>&1 | tr -d '\r')
    if ! printf '%s\n' "$output" | tail -1 | grep -qx "exit-status=0"; then
        failed=$((failed + 1))
        echo "FAILED: $title"
        printf '%s\n' "$output" | tail -15
    fi
done <"$list"
echo "$total scenarios, $failed failed"
[ "$total" -gt 0 ] && [ "$failed" -eq 0 ]
