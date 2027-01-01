#!/usr/bin/env bash
# Packs PocketNT for a Mac with an Apple chip (docs/macos.md): the app, build/PocketNT.app, which has the command inside, and the
# same as an archive, build/PocketNT-VERSION-macos-arm64.zip. The programs that run in
# its virtual machine are those of the Android app. Before it: build_kernel.sh, build_shell.sh and build_driver.sh, then
# build_linux.sh, build_guest.sh and build_host.sh in macos/. There is no Windows in it: each user gets that with setup.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
name=PocketNT-macos-arm64
out=$PWD/build/$name
version=$(sed -nE 's/.*versionName="([^"]*)".*/\1/p' app/AndroidManifest.xml)
archive=$PWD/build/PocketNT-$version-macos-arm64.zip
rm -rf "$out" "$archive"
mkdir -p "$out/windows" "$out/windows32" "$out/lib" "$out/licenses"

cp build/macos/pocketnt linux/setup.sh LICENSE ADDITIONAL-TERMS.md "$out/"
sed -E 's#\]\((\.\./)?([a-zA-Z-]+\.md)#](https://github.com/everettjf/PocketNT/blob/main/docs/\2#g' docs/macos.md > "$out/README.md"
cp build/guest/pntshell.exe build/guest/pnt{d3d,audio,sxs,ui,gl}{,64}.dll "$out/windows/"
for d in d3d audio sxs ui gl; do cp build/guest/pnt${d}32.dll "$out/windows32/pnt$d.dll"; done  # for SysWOW64
cp build/guest/pntshell.exe "$out/windows32/"  # as which 32-bit programs find it; the other one runs (spawn.cpp)
python3 scripts/get_windows.py --list > "$out/windows-images.txt"
cp build/macos/{libkrun.dylib,gvproxy,pntgpu,libMoltenVK.dylib,linux,linux.files,empty.img.gz} "$out/lib/"
cp build/macos/{libkrun,gvproxy,moltenvk}.txt "$out/licenses/"
cp macos/COPYING.linux "$out/licenses/linux.txt"
cp build/macos/linux.config "$out/licenses/linux.config"

chmod 755 "$out/pocketnt" "$out/setup.sh" "$out"/lib/{gvproxy,pntgpu,libkrun.dylib,libMoltenVK.dylib}
# With SIGN_AS, the name of a "Developer ID Application" certificate, it is as Apple's notary wants it (notarize_macos.sh).
sign() {
    local how=(-f -s "${SIGN_AS:--}")
    [ -z "${SIGN_AS:-}" ] || how+=(--timestamp --options runtime)
    local said
    said=$(codesign "${how[@]}" "$@" 2>&1) || { echo "$said" >&2; return 1; }
}
for f in libkrun.dylib gvproxy libMoltenVK.dylib pntgpu; do sign -i "com.pocketnt.${f%.dylib}" "$out/lib/$f"; done
sign -i com.pocketnt.command --entitlements macos/pocketnt.entitlements "$out/pocketnt"
# Who has a Windows with the drivers of another version gets these (macos/app/setup.m).
cat "$out"/windows/* "$out"/windows32/* | shasum -a 256 | cut -c1-64 > "$out/version"

app=$PWD/build/PocketNT.app
rm -rf "$app"
cp -R build/macos/PocketNT.app "$app"
cp -R "$out" "$app/Contents/Resources/pocketnt"
sign --entitlements macos/app/PocketNT.entitlements "$app"
codesign --verify --strict "$app"
ditto -c -k --norsrc --noextattr --keepParent "$app" "$archive"
echo "[macos] $app, $archive"
