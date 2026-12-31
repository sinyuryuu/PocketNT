#!/usr/bin/env bash
# Builds what PocketNT has for a computer's screen, sound and GPU on Linux, in build/linux-arm64 or build/linux-x64: the program with
# the window (linux/desktop), which is the sound, too, and the one with the Vulkan driver (driver/gpu).
#   linux/build_desktop.sh [arm64|x64]     (default: this computer's processor)
# In a container with Ubuntu 22.04, so that it runs with every glibc from 2.35 on. Needs Docker, or that system itself (IN_CONTAINER=1).
# SDL is under the zlib license, stb_truetype in the public domain, Vulkan's headers under Apache 2.0 or MIT.
set -euo pipefail
sdl=3.4.22 sdl_sum=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
vulkan=1.4.350 vulkan_sum=6dd105e5cc7ddab6e7b611ae2c1872740d1727557cc8bf9daf13d6de1e4b3999
stb=21866938dc8288aec83f31bb02e655a0d3847cd7 stb_sum=428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
cd "$(dirname "$0")/.."
case ${1:-$(uname -m)} in
    arm64 | aarch64) cpu=arm64 docker=arm64 ;;
    x64 | x86_64) cpu=x64 docker=amd64 ;;
    *) echo "usage: $0 [arm64|x64]" >&2; exit 2 ;;
esac
out=$PWD/build/linux-$cpu from=$PWD/build/linux-src
if [ "${IN_CONTAINER:-0}" = 0 ]; then
    mkdir -p "$from" "$out"
    get() {  # address, name, hash
        [ -f "$from/$2" ] || curl -fsSL --retry 3 -o "$from/$2" "$1"
        [ "$(openssl dgst -sha256 -r "$from/$2" | cut -d' ' -f1)" = "$3" ] || { echo "$1 is another file than it was" >&2; exit 1; }
    }
    get "https://github.com/libsdl-org/SDL/releases/download/release-$sdl/SDL3-$sdl.tar.gz" "sdl-$sdl.tar.gz" $sdl_sum
    get "https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v$vulkan.tar.gz" "vulkan-$vulkan.tar.gz" $vulkan_sum
    get "https://raw.githubusercontent.com/nothings/stb/$stb/stb_truetype.h" stb_truetype.h $stb_sum
    [ -d "$from/SDL3-$sdl" ] || tar -xzf "$from/sdl-$sdl.tar.gz" -C "$from"
    [ -d "$from/Vulkan-Headers-$vulkan" ] || tar -xzf "$from/vulkan-$vulkan.tar.gz" -C "$from"
    image=pocketnt-desktop-build:$cpu
    docker build -q --platform linux/$docker -t $image - >/dev/null <<'D'
FROM ubuntu:22.04
RUN apt-get update -q && DEBIAN_FRONTEND=noninteractive apt-get install -yq --no-install-recommends g++ cmake ninja-build pkg-config \
    libasound2-dev libpulse-dev libpipewire-0.3-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev \
    libxkbcommon-dev libdrm-dev libgbm-dev libgl1-mesa-dev libgles2-mesa-dev libegl1-mesa-dev libdbus-1-dev libibus-1.0-dev libudev-dev \
    libvulkan-dev libwayland-dev wayland-protocols libdecor-0-dev && rm -rf /var/lib/apt/lists/*
D
    exec docker run --rm --platform linux/$docker --user "$(id -u):$(id -g)" -e IN_CONTAINER=1 -v "$PWD:$PWD" -w "$PWD" $image linux/build_desktop.sh $cpu
fi
cmake -S linux/desktop -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_SOURCE="$from/SDL3-$sdl" -DSTB="$from" -DVULKAN="$from/Vulkan-Headers-$vulkan/include" >"$out/configure.txt" || { tail -30 "$out/configure.txt"; exit 1; }
cmake --build "$out" >"$out/build.txt" 2>&1 || { grep -A5 "error" "$out/build.txt" | head -40; exit 1; }
grep "warning:" "$out/build.txt" | grep -v "/SDL3-" || true
ln -sf pocketnt-desktop "$out/pntsound"
ls -l "$out"/{pocketnt-desktop,pntgpu,pntvk}
