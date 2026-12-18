#!/bin/bash
# Runs the unit scenarios of webfront_mobile_tests on a booted simulator, each in a process of its own as CTest does on a desktop: the
# scenarios share the static state of the mock sockets, and several of them assume to be alone in their process.
#   RunUnitScenarios.sh <webfront_mobile_tests> [simulator name or UDID, default: booted]
set -uo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
tests=$1
device=${2:-booted}
list=$(mktemp)
xcrun simctl spawn "$device" "$tests" --list >"$list" 2>/dev/null || { echo "the scenarios cannot be listed"; exit 1; }
total=0
failed=0
while IFS= read -r title; do
    [ -n "$title" ] || continue
    total=$((total + 1))
    if ! output=$(xcrun simctl spawn "$device" "$tests" --exact "$title" 2>&1); then
        failed=$((failed + 1))
        echo "FAILED: $title"
        echo "$output" | tail -15
    fi
done <"$list"
echo "$total scenarios, $failed failed"
[ "$total" -gt 0 ] && [ "$failed" -eq 0 ]
