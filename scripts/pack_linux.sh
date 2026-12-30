#!/usr/bin/env bash
# Packs PocketNT for an ARM64 computer with Linux (docs/linux.md): build/PocketNT-linux-arm64.tar.gz. The programs are
# those of the Android app, which need nothing of Android. build_kernel.sh, build_shell.sh and build_driver.sh come
# first. There is no Windows in it: each user gets that from Microsoft with setup.sh.
set -euo pipefail
cd "$(dirname "$0")/.."
name=PocketNT-linux-arm64
out=build/$name
rm -rf "$out" "$out.tar.gz"
mkdir -p "$out/windows"
cp build/android/pocketnt build/android/pntsetup linux/setup.sh LICENSE ADDITIONAL-TERMS.md "$out/"
sed -E 's#\]\((\.\./)?([a-zA-Z-]+\.md)#](https://github.com/everettjf/PocketNT/blob/main/docs/\2#g' docs/linux.md > "$out/README.md"
cp build/guest/pntshell.exe build/guest/pnt{d3d,audio,sxs,ui,gl}{,64}.dll "$out/windows/"
python3 scripts/get_windows.py --list > "$out/windows-images.txt"
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
ndk="${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* | sort -V | tail -1)}"
"$(ls "$ndk"/toolchains/llvm/prebuilt/*/bin/llvm-strip | head -1)" --strip-debug "$out/pocketnt" "$out/pntsetup"
chmod 755 "$out/pocketnt" "$out/pntsetup" "$out/setup.sh"
plain=()
tar --version | grep -q bsdtar && plain=(--no-xattrs --no-mac-metadata)  # macOS: what other systems would complain about
tar ${plain[@]+"${plain[@]}"} -czf "$out.tar.gz" -C build "$name"
echo "[linux] $out.tar.gz"
