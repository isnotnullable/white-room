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
# To the background and killed there, as Android does when memory is short.
adb shell input keyevent HOME; sleep 3
adb shell am kill $app; sleep 1
if adb shell pidof $app; then echo "still there after am kill"; fi
start; shot 3-recovered 8; running recovery
adb shell settings put system accelerometer_rotation 0
adb shell settings put system user_rotation 1; shot 4-sideways 4; running rotation
adb shell settings put system user_rotation 0; shot 5-upright 4; running rotation
adb logcat -d > "$out/log.txt"
! grep -E "FATAL EXCEPTION|Fatal signal" "$out/log.txt"
