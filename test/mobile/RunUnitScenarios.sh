#!/bin/bash
# Runs the unit scenarios of webfront_mobile_tests on a booted simulator, each in a process of its own as CTest does on a desktop: the
# scenarios share the static state of the mock sockets, and several of them assume to be alone in their process.
#   RunUnitScenarios.sh <webfront_mobile_tests> [simulator name or UDID, default: booted]
set -uo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
tests=$1
device=${2:-booted}
list=$(mktemp)
errors=$(mktemp)
trap 'rm -f "$list" "$errors"' EXIT
xcrun simctl spawn "$device" "$tests" --list >"$list" 2>"$errors"
status=$?
if [ "$status" -ne 0 ]; then
    # simctl gives the signal or the error of the system on its error output, and nothing else says which it was.
    echo "the scenarios cannot be listed: exit status $status, $(grep -c . "$list") titles received"
    tail -30 "$errors"
    ls -l "$tests"
    echo "simulator asked for: $device; booted ones:"
    xcrun simctl list devices booted
    exit 1
fi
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
