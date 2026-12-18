#!/bin/bash
# Installs the spike on the connected device or emulator, runs it in one mode and prints its two reports.
#   run.sh <app-release.apk> <direct|loopback>
set -euo pipefail
adb=${ADB:-adb}
apk=$1; mode=$2; package=org.webfront.spike
$adb install -r "$apk" >/dev/null
$adb shell am force-stop $package
$adb shell run-as $package rm -f files/report.json files/native-to-js.json
$adb shell am start -W -n $package/.Spike --es mode "$mode" >/dev/null
for _ in $(seq 1 180); do
    $adb shell run-as $package test -f files/native-to-js.json 2>/dev/null && break
    sleep 1
done
# Sockets in the LISTEN state owned by the application (the shell may read /proc/net/tcp, the application may not): none when direct.
uid=$($adb shell run-as $package id -u | tr -d '\r')
echo "listening sockets of uid $uid: $($adb shell "cat /proc/net/tcp /proc/net/tcp6" | awk -v uid="$uid" '$4=="0A" && $8==uid' | wc -l)"
$adb shell run-as $package cat files/report.json || echo "(no report.json)"; echo
$adb shell run-as $package cat files/native-to-js.json || echo "(no native-to-js.json)"; echo
$adb shell am force-stop $package
