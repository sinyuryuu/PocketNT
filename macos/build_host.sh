#!/usr/bin/env bash
# Builds what runs on the Mac itself, in build/macos: the command pocketnt (host/), PocketNT.app (app/) without what pack_macos.sh puts into it, and what it uses from others: libkrun, which makes
# a virtual machine with the Mac's own hypervisor, and gvproxy, its network. Both are under the Apache license, version 2.
# gvproxy is unchanged, libkrun has libkrun.patch. Needs Xcode's command line tools, Rust and Go.
set -euo pipefail
libkrun=v2.0.0 libkrun_commit=35010041be248e17d662730b1869d249151918e2
gvproxy=v0.9.1 gvproxy_commit=e161590892af8049457a588201bead5788f604fc
export MACOSX_DEPLOYMENT_TARGET=14.0
cd "$(dirname "$0")/.."
out=$PWD/build/macos
mkdir -p "$out/src"
source_of() {  # directory, address, tag, commit
    [ -d "$out/src/$1/.git" ] || git clone -q --depth 1 -b "$3" "$2" "$out/src/$1"
    git -C "$out/src/$1" checkout -qf "$3"
    [[ $(git -C "$out/src/$1" rev-parse HEAD) == "$4"* ]] || { echo "$1: $3 is another commit than it was" >&2; exit 1; }
}
source_of libkrun https://github.com/containers/libkrun.git $libkrun $libkrun_commit
source_of gvisor-tap-vsock https://github.com/containers/gvisor-tap-vsock.git $gvproxy $gvproxy_commit
(
    git -C "$out/src/libkrun" apply "$PWD/macos/libkrun.patch"
    cd "$out/src/libkrun"
    export LIBCLANG_PATH=${LIBCLANG_PATH:-$(dirname "$(xcrun -f clang)")/../lib}
    export DYLD_FALLBACK_LIBRARY_PATH=$LIBCLANG_PATH
    # Without its own first program for the Linux: PocketNT has one.
    cargo build -q --locked --release -p libkrun --no-default-features --features ffi,blk,net
    cp target/release/libkrun.dylib "$out/libkrun.dylib"
)
(cd "$out/src/gvisor-tap-vsock" && CGO_ENABLED=0 go build -trimpath -ldflags "-s -w" -o "$out/gvproxy" ./cmd/gvproxy)
cp "$out/src/libkrun/LICENSE" "$out/libkrun.txt"
cp "$out/src/gvisor-tap-vsock/LICENSE" "$out/gvproxy.txt"
strip -x "$out/libkrun.dylib"
install_name_tool -id @rpath/libkrun.dylib "$out/libkrun.dylib" 2>/dev/null
xcrun clang -std=gnu2x -O2 -Wall -Wextra -Werror -Wno-unused-parameter -I "$out/src/libkrun/include" macos/host/*.c -o "$out/pocketnt"
app=$out/PocketNT.app
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
xcrun clang -std=gnu2x -fobjc-arc -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-parentheses -I "$out/src/libkrun/include" macos/app/*.m macos/host/{client,machine}.c \
    -framework Cocoa -framework Metal -framework QuartzCore -framework Carbon -o "$app/Contents/MacOS/PocketNT"
version=$(sed -nE 's/.*versionName="([^"]*)".*/\1/p' app/AndroidManifest.xml) code=$(sed -nE 's/.*versionCode="([^"]*)".*/\1/p' app/AndroidManifest.xml)
sed -e "s/@VERSION@/$version/" -e "s/@CODE@/$code/" macos/app/Info.plist > "$app/Contents/Info.plist"
icons=$(mktemp -d)/icon.iconset
mkdir "$icons"
sips -s format png -Z 1024 site/static/icon.svg --out "$icons/all.png" >/dev/null
for n in 16 32 128 256 512; do
    sips -z $n $n "$icons/all.png" --out "$icons/icon_${n}x$n.png" >/dev/null
    sips -z $((n * 2)) $((n * 2)) "$icons/all.png" --out "$icons/icon_${n}x$n@2x.png" >/dev/null
done
rm "$icons/all.png"
iconutil -c icns "$icons" -o "$app/Contents/Resources/icon.icns"
for f in libkrun.dylib gvproxy; do codesign -f -s "${SIGN_AS:--}" "$out/$f" 2>/dev/null; done
codesign -f -s "${SIGN_AS:--}" --entitlements macos/pocketnt.entitlements "$out/pocketnt" 2>/dev/null
ls -l "$out"/{pocketnt,libkrun.dylib,gvproxy}
