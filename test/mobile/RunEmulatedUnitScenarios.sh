#!/bin/bash
# Runs the unit scenarios of a binary built for another machine, each in a process of its own as CTest does on a desktop,
# under an emulator: the scenarios share the static state of the mock sockets, and several assume to be alone.
#   RunEmulatedUnitScenarios.sh <tests> <emulator> [arguments of the emulator...]
# JOBS (default 4) bounds the processes at once. A delay of the scenarios is multiplied by WEBFRONT_TEST_TIMEOUT_FACTOR.
set -uo pipefail
tests=$1
shift
list=$(mktemp)
failures=$(mktemp -d)
trap 'rm -rf -- "$list" "$failures"' EXIT
"$@" "$tests" --list >"$list" || { echo "the scenarios cannot be listed"; exit 1; }
total=0
while IFS= read -r title; do
    [ -n "$title" ] || continue
    total=$((total + 1))
    (
        if ! output=$("$@" "$tests" --exact "$title" 2>&1); then
            { echo "FAILED: $title"; echo "$output" | tail -15; } >"$failures/$total"
        fi
    ) </dev/null &
    while [ "$(jobs -rp | wc -l)" -ge "${JOBS:-4}" ]; do wait -n; done
done <"$list"
wait
failed=0
for report in "$failures"/*; do
    [ -f "$report" ] || continue
    failed=$((failed + 1))
    cat "$report"
done
echo "$total scenarios, $failed failed"
[ "$total" -gt 0 ] && [ "$failed" -eq 0 ]
