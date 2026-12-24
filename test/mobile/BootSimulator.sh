#!/bin/bash
# Prints the identifier of a booted iPhone simulator, booting (and creating, if the machine has none) one for iOS 16.4 or later.
#   UDID=$(test/mobile/BootSimulator.sh)
# Used by the CI job of the simulator and by anyone running the scripts of test/mobile/ by hand.
set -euo pipefail
export DEVELOPER_DIR=${DEVELOPER_DIR:-/Applications/Xcode.app/Contents/Developer}
booted=$(xcrun simctl list devices booted -j | python3 -c '
import json, sys
for runtime, devices in json.load(sys.stdin)["devices"].items():
    for device in devices:
        if device["state"] == "Booted" and "iPhone" in device["name"]:
            print(device["udid"]); raise SystemExit
')
if [ -n "$booted" ]; then echo "$booted"; exit 0; fi
udid=$(xcrun simctl list devices available -j | python3 -c '
import json, sys, re
best = None
for runtime, devices in json.load(sys.stdin)["devices"].items():
    match = re.search(r"iOS-(\d+)-(\d+)", runtime)
    if not match or (int(match.group(1)), int(match.group(2))) < (16, 4):
        continue
    for device in devices:
        if "iPhone" in device["name"] and (best is None or (int(match.group(1)), int(match.group(2))) > best[0]):
            best = ((int(match.group(1)), int(match.group(2))), device["udid"])
print(best[1] if best else "")
')
if [ -z "$udid" ]; then
    runtime=$(xcrun simctl list runtimes available -j | python3 -c '
import json, sys
runtimes = [r for r in json.load(sys.stdin)["runtimes"] if r["platform"] == "iOS" and r["isAvailable"]]
print(runtimes[-1]["identifier"] if runtimes else "")
')
    [ -n "$runtime" ] || { echo "no iOS simulator runtime is installed" >&2; exit 1; }
    type=$(xcrun simctl list devicetypes -j | python3 -c '
import json, sys
types = [t for t in json.load(sys.stdin)["devicetypes"] if "iPhone" in t["name"]]
print(types[-1]["identifier"])
')
    udid=$(xcrun simctl create wf-iphone "$type" "$runtime")
fi
xcrun simctl boot "$udid" >/dev/null 2>&1 || true
xcrun simctl bootstatus "$udid" -b >/dev/null 2>&1
echo "$udid"
