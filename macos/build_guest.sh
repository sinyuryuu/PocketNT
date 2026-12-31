#!/usr/bin/env bash
# Makes what the Linux of the Mac's virtual machine starts with, in build/macos: linux.files, its four programs, which are
# guest/init.c the kernel, the setup and the sound of PocketNT (scripts/build_kernel.sh comes first), and an empty disk.
# Needs the NDK, as they do, and mke2fs (on a Mac: brew install e2fsprogs).
set -euo pipefail
cd "$(dirname "$0")/.."
out=$PWD/build/macos
mkdir -p "$out"
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
ndk="${ANDROID_NDK_HOME:-$(ls -d "$sdk"/ndk/* | sort -V | tail -1)}"
tools=$(ls -d "$ndk"/toolchains/llvm/prebuilt/*/bin | head -1)
mke2fs=$(PATH="$PATH:/opt/homebrew/opt/e2fsprogs/sbin:/usr/sbin:/sbin" command -v mke2fs) || { echo "mke2fs is not installed: brew install e2fsprogs" >&2; exit 1; }
# What the Linux has besides the disk: four programs. The Mac's cpio notes who made them, so they are made root's here.
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"$tools/aarch64-linux-android29-clang" -static -Os -s -Wall -Wextra -Werror -Wno-unused-result macos/guest/init.c -o "$work/init"
"$tools/llvm-strip" --strip-debug build/android/pocketnt -o "$work/pocketnt"
"$tools/llvm-strip" --strip-debug build/android/pntsetup -o "$work/pntsetup"
"$tools/llvm-strip" --strip-debug build/android/pntsound-mac -o "$work/pntsound"
chmod 755 "$work"/*
python3 - "$work" > "$out/linux.files" <<'P'
import pathlib, sys
out = sys.stdout.buffer
def entry(n, name, mode, data):
    head = [n, mode, 0, 0, 1, 0, len(data), 0, 0, 0, 0, len(name) + 1, 0]
    for part in ("070701" + "".join(f"{v:08X}" for v in head)).encode() + name.encode() + b"\0", data:
        out.write(part + b"\0" * (-len(part) % 4))
for n, name in enumerate(("init", "pocketnt", "pntsetup", "pntsound"), 1):
    entry(n, name, 0o100755, (pathlib.Path(sys.argv[1]) / name).read_bytes())
entry(0, "TRAILER!!!", 0, b"")
P
# The disk to begin with: small, but laid out so that it can grow to the size of any Mac's.
"$mke2fs" -q -t ext4 -m 0 -J size=128 -E lazy_itable_init=1 "$work/empty.img" 512M
gzip -9nc "$work/empty.img" > "$out/empty.img.gz"

ls -l "$out"/{linux.files,empty.img.gz}
