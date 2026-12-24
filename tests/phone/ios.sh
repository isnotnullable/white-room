#!/bin/bash
# SPDX-License-Identifier: MIT
# ios.sh WhiteRoom.app pictures: the same on an iPhone and an iPad simulator.
set -eu
app=$1 out=$2 id=io.github.isnotnullable.whiteroom
mkdir -p "$out"
for kind in iPhone iPad; do
  dev=$(xcrun simctl list devices available | grep -E "^ +$kind" | head -1 | grep -oE '[0-9A-F-]{36}')
  xcrun simctl bootstatus "$dev" -b > /dev/null
  xcrun simctl install "$dev" "$app"
  SIMCTL_CHILD_SDL_LOGGING=verbose xcrun simctl launch --stderr="$PWD/$out/$kind.txt" "$dev" $id
  sleep 12
  xcrun simctl io "$dev" screenshot "$out/$kind.png"
  xcrun simctl spawn "$dev" launchctl list | grep $id
  cat "$out/$kind.txt"
  xcrun simctl shutdown "$dev"
done
