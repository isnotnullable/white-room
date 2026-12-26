#!/bin/bash
# SPDX-License-Identifier: MIT
# ios-use.sh WhiteRoom.app pictures: use the app on an iPhone simulator.
set -eu -o pipefail
here=$(cd "$(dirname "$0")" && pwd); app=$(cd "$1" && pwd); mkdir -p "$2"; out=$(cd "$2" && pwd)
cmake -S "$here/ios" -B use -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator \
  -DCMAKE_OSX_ARCHITECTURES="$(uname -m)" > /dev/null
cmake --build use --config Debug -- -quiet CODE_SIGN_IDENTITY=-
runner=$(find "$PWD/use" -name '*-Runner.app' -type d | head -1)
test -d "$runner"
cat > use/use.xctestrun <<X
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>use</key><dict>
<key>IsUITestBundle</key><true/>
<key>TestHostPath</key><string>$runner</string>
<key>TestHostBundleIdentifier</key><string>$(/usr/libexec/PlistBuddy -c "Print CFBundleIdentifier" "$runner/Info.plist")</string>
<key>TestBundlePath</key><string>__TESTHOST__/PlugIns/$(basename "$(find "$runner/PlugIns" -name '*.xctest' | head -1)")</string>
<key>UITargetAppPath</key><string>$app</string>
<key>EnvironmentVariables</key><dict><key>PICTURES</key><string>$out</string></dict>
<key>TestingEnvironmentVariables</key><dict>
<key>DYLD_FRAMEWORK_PATH</key><string>__PLATFORMS__/iPhoneSimulator.platform/Developer/Library/Frameworks</string>
<key>DYLD_LIBRARY_PATH</key><string>__PLATFORMS__/iPhoneSimulator.platform/Developer/usr/lib</string></dict>
</dict></dict></plist>
X
dev=$(xcrun simctl list devices available | grep -E "^ +iPhone" | head -1 | grep -oE '[0-9A-F-]{36}')
xcrun simctl bootstatus "$dev" -b > /dev/null
xcrun simctl uninstall "$dev" io.github.isnotnullable.whiteroom || true
xcrun simctl install "$dev" "$app"
data=$(xcrun simctl get_app_container "$dev" io.github.isnotnullable.whiteroom data)
# What the app wrote and when, and the events it saw.
( while sleep 1; do date +%T; find "$data/Library/Application Support" -type f -exec ls -l {} +; done > "$out/files.txt" 2>&1 ) & watch=$!
start=$(date "+%Y-%m-%d %H:%M:%S") code=0
xcodebuild test-without-building -xctestrun use/use.xctestrun -destination "id=$dev" 2>&1 | tail -60 || code=$?
kill $watch
xcrun simctl spawn "$dev" log show --style compact --start "$start" --predicate 'process == "WhiteRoom"' > "$out/app.txt" 2>&1 || true
cp ~/Library/Logs/DiagnosticReports/WhiteRoom* "$out" 2> /dev/null || true
exit $code
