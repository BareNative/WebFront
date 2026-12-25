#!/bin/bash
# Boots an Android emulator (API 35, x86_64) headless and waits until the system is ready; prints its serial. Creates the virtual
# device when the machine has none of that name. Used by the CI job of the emulator and by anyone running test/mobile/ by hand.
#   serial=$(test/mobile/BootEmulator.sh [avd name, default wf35])
# Needs ANDROID_HOME (or ANDROID_SDK_ROOT) with cmdline-tools, platform-tools, emulator and the system image
#   system-images;android-35;google_apis;x86_64
set -euo pipefail
sdk=${ANDROID_HOME:-${ANDROID_SDK_ROOT:?set ANDROID_HOME}}
name=${1:-wf35}
adb=$sdk/platform-tools/adb
# avdmanager and the emulator must look at the same directory, whatever the machine sets.
export ANDROID_AVD_HOME=${ANDROID_AVD_HOME:-$HOME/.android/avd}
mkdir -p "$ANDROID_AVD_HOME"
if ! "$sdk/emulator/emulator" -list-avds | grep -qx "$name"; then
    echo no | "$sdk/cmdline-tools/latest/bin/avdmanager" create avd -n "$name" -k "system-images;android-35;google_apis;x86_64" -d pixel_6 >&2
    "$sdk/emulator/emulator" -list-avds | grep -qx "$name" || { echo "the virtual device $name was not created in $ANDROID_AVD_HOME" >&2; exit 1; }
    # Half the width, height and density of the phone: the same layout for a quarter of the pixels, which the processor draws. At the full
    # size a frame of the scene of RunAndroidScene.sh takes 0.75 s on a hosted runner, against the second an engine has to give a surface back.
    sed -i -e 's/^hw\.lcd\.width *=.*/hw.lcd.width = 540/' -e 's/^hw\.lcd\.height *=.*/hw.lcd.height = 1200/' \
        -e 's/^hw\.lcd\.density *=.*/hw.lcd.density = 210/' "$ANDROID_AVD_HOME/$name.avd/config.ini"
fi
serial=$("$adb" devices | awk '/^emulator-[0-9]+\tdevice$/ {print $1; exit}')
if [ -z "$serial" ]; then
    # The console of its kernel goes to the log too: Android may start again under a test, and says nowhere else why.
    # The kernel of Android 15 (6.6) wants 128 KB in one piece for each packet it sends to adb. In the 2.5 GB the emulator gives by default
    # there may be none left, and adbd then loses its connection: 39 screenshots of 192 with the memory filled, 1 of 688 with 4 GB (#1115).
    nohup "$sdk/emulator/emulator" -avd "$name" -memory 4096 -show-kernel -no-window -no-audio -no-boot-anim -no-snapshot -gpu swiftshader_indirect -accel on \
        >"${TMPDIR:-/tmp}/wf-emulator.log" 2>&1 &
    timeout 300 "$adb" wait-for-device || { echo "no emulator appeared on adb" >&2; tail -40 "${TMPDIR:-/tmp}/wf-emulator.log" >&2; exit 1; }
    serial=$("$adb" devices | awk '/^emulator-[0-9]+\t/ {print $1; exit}')
fi
for _ in $(seq 1 180); do
    [ "$("$adb" -s "$serial" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] && { echo "$serial"; exit 0; }
    sleep 2
done
echo "the emulator did not finish booting" >&2
tail -40 "${TMPDIR:-/tmp}/wf-emulator.log" >&2 || true
exit 1
