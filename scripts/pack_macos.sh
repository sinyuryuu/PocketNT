#!/usr/bin/env bash
# Packs PocketNT for a Mac with an Apple chip (docs/macos.md): the command, build/PocketNT-macos-arm64.tar.gz, and the app, which
# has the command inside, build/PocketNT.app and build/PocketNT-macos-app-arm64.zip. The programs that run in
# its virtual machine are those of the Android app. Before it: build_kernel.sh, build_shell.sh and build_driver.sh, then
# build_linux.sh, build_guest.sh and build_host.sh in macos/. There is no Windows in it: each user gets that with setup.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
name=PocketNT-macos-arm64
out=$PWD/build/$name
rm -rf "$out" "$out.tar.gz"
mkdir -p "$out/windows" "$out/lib" "$out/licenses"

cp build/macos/pocketnt linux/setup.sh LICENSE ADDITIONAL-TERMS.md "$out/"
sed -E 's#\]\((\.\./)?([a-zA-Z-]+\.md)#](https://github.com/everettjf/PocketNT/blob/main/docs/\2#g' docs/macos.md > "$out/README.md"
cp build/guest/pntshell.exe build/guest/pnt{d3d,audio,sxs,ui,gl}{,64}.dll "$out/windows/"
python3 scripts/get_windows.py --list > "$out/windows-images.txt"
cp build/macos/{libkrun.dylib,gvproxy,linux,linux.files,empty.img.gz} "$out/lib/"
cp build/macos/{libkrun,gvproxy}.txt "$out/licenses/"
cp macos/COPYING.linux "$out/licenses/linux.txt"
cp build/macos/linux.config "$out/licenses/linux.config"

chmod 755 "$out/pocketnt" "$out/setup.sh" "$out/lib/gvproxy" "$out/lib/libkrun.dylib"
# Who has a Windows with the drivers of another version gets these (macos/app/setup.m).
cat "$out"/windows/* | shasum -a 256 | cut -c1-64 > "$out/version"
tar --no-xattrs --no-mac-metadata -czf "$out.tar.gz" -C build "$name"
echo "[macos] $out.tar.gz"

app=$PWD/build/PocketNT.app
rm -rf "$app" build/PocketNT-macos-app-arm64.zip
cp -R build/macos/PocketNT.app "$app"
cp -R "$out" "$app/Contents/Resources/pocketnt"
for f in lib/libkrun.dylib lib/gvproxy; do codesign -f -s "${SIGN_AS:--}" "$app/Contents/Resources/pocketnt/$f" 2>/dev/null; done
codesign -f -s "${SIGN_AS:--}" --entitlements macos/pocketnt.entitlements "$app/Contents/Resources/pocketnt/pocketnt" 2>/dev/null
codesign -f -s "${SIGN_AS:--}" "$app" 2>/dev/null
codesign --verify --strict "$app"
ditto -c -k --keepParent "$app" build/PocketNT-macos-app-arm64.zip
echo "[macos] $app, $PWD/build/PocketNT-macos-app-arm64.zip"
