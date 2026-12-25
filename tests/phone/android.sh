#!/bin/bash
# SPDX-License-Identifier: MIT
# android.sh app.apk pictures: start the app on the connected Android device,
# use it with a finger, and fail if it does not survive that.
set -eu
apk=$1 out=$2 app=io.github.isnotnullable.whiteroom
mkdir -p "$out"
shot() { sleep "${2:-2}"; adb exec-out screencap -p > "$out/$1.png"; }
running() { adb shell pidof $app > /dev/null || { echo "The app is gone after: $1"; adb logcat -d > "$out/log.txt"
  grep -E " (SDL|AndroidRuntime|DEBUG|libc|ActivityManager) *:|SDL/" "$out/log.txt" | tail -80; exit 1; }; }
start() { adb shell am start -W -n $app/.WhiteRoomActivity; }

adb install -r "$apk"
adb logcat -c
start; shot 1-start 8; running start
read -r w h < <(adb shell wm size | tail -1 | grep -oE '[0-9]+x[0-9]+' | tr x ' ')
adb shell input swipe $((w/4)) $((h/3)) $((w*3/4)) $((h/2)) 600; shot 2-stroke; running drawing
fingers() { "$(dirname "$0")/fingers.py" "$w" "$h" "$@"; }
adb root; sleep 3; adb wait-for-device
fingers "$((w/4)),$((h/2)) $((w*3/4)),$((h/2))" 40 up; shot 2-undone; running "a tap with two fingers"
fingers "$((w/4)),$((h/2)) $((w/2)),$((h*9/20)) $((w*3/4)),$((h/2))" 40 up; shot 2-redone; running "a tap with three fingers"
fingers "$((w*2/5)),$((h/2)) $((w*3/5)),$((h/2))" 50 "$((w/3)),$((h/2)) $((w*2/3)),$((h/2))" 50 "$((w/5)),$((h/2)) $((w*4/5)),$((h/2))" 50 up
shot 2-zoomed; running "zooming with two fingers"
# To the background and killed there, as Android does when memory is short.
adb shell input keyevent HOME; sleep 3
adb shell am kill $app; sleep 1
if adb shell pidof $app; then echo "still there after am kill"; fi
start; shot 3-recovered 8; running recovery
adb shell settings put system accelerometer_rotation 0
adb shell settings put system user_rotation 1; shot 4-sideways 4; running rotation
adb shell settings put system user_rotation 0; shot 5-upright 4; running rotation
# A new wallpaper changes the colours of the system, with the app open.
adb shell cmd overlay enable com.android.internal.display.cutout.emulation.corner; shot 6-overlay 6; running "a change of theme"
# The system throws the window away and keeps the process.
adb shell input swipe $((w/4)) $((h/2)) $((w*3/4)) $((h/3)) 600; sleep 1
adb shell wm density 500; shot 7-bigger-display 10; running "a new display size"
adb shell wm density reset; shot 8-normal-display 10; running "a new display size"
# The 3D view: Menu > View > Material and shader workspace.
tap() { adb shell input tap $((w*$1/540)) $((h*$2/1170)); sleep 2; }
tap 60 182; tap 471 251; tap 233 692; shot 9-model 10; running "opening the 3D view"
adb logcat -d > "$out/log.txt"
grep -E " SDL  |SDL/APP" "$out/log.txt" | tail -60
! grep -E "FATAL EXCEPTION|Fatal signal" "$out/log.txt"
