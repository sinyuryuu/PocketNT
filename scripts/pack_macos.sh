#!/usr/bin/env bash
# Packs PocketNT for a Mac with an Apple chip (docs/macos.md): build/PocketNT-macos-arm64.tar.gz. The programs that run in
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
tar --no-xattrs --no-mac-metadata -czf "$out.tar.gz" -C build "$name"
echo "[macos] $out.tar.gz"
