#!/bin/bash
# Says what became of the emulator BootEmulator.sh started, after a test that failed: whether it still runs, the end of its log, its crash
# reports and what the kernel killed. An emulator that ends by itself leaves nothing else, and adb only says that the device is gone.
#   EmulatorPostMortem.sh
set -u
if pgrep -f 'qemu-system-x86_64' >/dev/null; then echo "the emulator still runs"; else echo "the emulator is gone"; fi
echo "--- its log"
tail -60 "${TMPDIR:-/tmp}/wf-emulator.log" 2>/dev/null || echo "none"
echo "--- its crash reports"
find "${TMPDIR:-/tmp}" -path '*emu-crash*' -type f -size +0 2>/dev/null | head -20
echo "--- the kernel"
sudo -n dmesg 2>/dev/null | grep -iE 'out of memory|oom-kill|segfault|general protection|trap ' | tail -10
free -m
exit 0
