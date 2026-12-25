#!/bin/bash
# Says what became of the emulator BootEmulator.sh started, after a test that failed: whether it still runs, whether Android started again
# inside it and why, what both ends of adb say of their connection, the end of the emulator's log with the console of the kernel, and what
# the machine's kernel killed. adb only says that the device is gone, or offline.
#   EmulatorPostMortem.sh
set -u
sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}
adb=${ADB:-${sdk:+$sdk/platform-tools/}adb}
log=${TMPDIR:-/tmp}/wf-emulator.log
guest() { timeout 20 "$adb" shell "$@" </dev/null 2>&1 | tr -d '\r'; }
if pgrep -f 'qemu-system-x86_64' >/dev/null; then echo "the emulator still runs"; else echo "the emulator is gone"; fi
# Its own log says when the server lost the device, and on which error.
echo "--- the adb server"
tail -30 "${TMPDIR:-/tmp}/adb.$(id -u).log" 2>/dev/null || echo "no log"
if timeout 90 "$adb" wait-for-device 2>/dev/null; then
    echo "--- Android"
    guest 'date; uptime; ps -A -o PID,ETIME,NAME | grep -w adbd; logcat -d -b all -s adbd | tail -40'
    guest getprop | grep -iE 'boot.*reason|sys.boot_completed'
    # This starts adbd again: what the console of the kernel says of adbd from here on is the doing of this script.
    timeout 20 "$adb" root >/dev/null 2>&1 && sleep 3
    guest 'ls /data/tombstones /sys/fs/pstore; for each in $(ls -t /data/tombstones/* 2>/dev/null | grep -v pb$ | head -2); do head -40 $each; done'
    guest dumpsys dropbox | grep -iE 'crash|kmsg|boot|watchdog|tombstone|lowmem' | tail -20
fi
echo "--- its log"
grep -vE 'UNSUPPORTED: curExtension' "$log" 2>/dev/null | grep -iE 'panic|oops|BUG:|critical process|reboot|killed process|out of memory|received signal' | tail -40
# The registers and the call trace of a panic, which ends Android without a word on adb.
grep -m1 -B8 -A70 -aE 'BUG: |Oops: |Kernel panic' "$log" 2>/dev/null
echo "--- the end of its log"
grep -vE 'UNSUPPORTED: curExtension' "$log" 2>/dev/null | tail -40 || echo "none"
echo "--- its crash reports"
find "${TMPDIR:-/tmp}" -path '*emu-crash*' -type f -size +0 2>/dev/null | head -20
echo "--- the machine's kernel"
sudo -n dmesg 2>/dev/null | grep -iE 'out of memory|oom-kill|segfault|general protection|trap ' | tail -10
free -m
exit 0
