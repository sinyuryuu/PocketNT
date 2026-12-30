#!/usr/bin/env bash
# Builds the Linux for the Mac's virtual machine: build/macos/linux, from the source of kernel.org with linux.config.
# On an ARM64 Linux with a compiler, or on a Mac with Docker, in a container that is gone afterwards.
#
# The Linux kernel is under the GPL, version 2. Its source is what is downloaded here, unchanged.
set -euo pipefail
version=6.12.121 sha=7b2d2012e6ec4014dd5c4762100e110bc48ee03852ca687afde8a21e85d62608
cd "$(dirname "$0")/.."
mkdir -p build/macos/src
if [ "$(uname -s)" = Darwin ]; then
    exec docker run --rm --platform linux/arm64 -v "$PWD/macos:/pnt/macos:ro" -v "$PWD/build/macos:/pnt/build/macos" debian:bookworm bash -euc '
        apt-get update -qq
        apt-get install -yqq --no-install-recommends build-essential bc flex bison libssl-dev libelf-dev curl ca-certificates xz-utils >/dev/null
        exec bash /pnt/macos/build_linux.sh'
fi
[ "$(uname -m)" = aarch64 ] || { echo "This needs an ARM64 Linux." >&2; exit 1; }
archive=$PWD/build/macos/src/linux-$version.tar.xz
[ -s "$archive" ] || { curl -fsSL --retry 5 "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$version.tar.xz" -o "$archive.part" && mv "$archive.part" "$archive"; }
echo "$sha  $archive" | sha256sum -c - >/dev/null
here=$PWD work=$(mktemp -d)  # not in the shared folder, which does not tell a.h from A.h
trap 'rm -rf "$work"' EXIT
tar -xf "$archive" -C "$work"
cd "$work/linux-$version"
export KBUILD_BUILD_USER=pocketnt KBUILD_BUILD_HOST=pocketnt KBUILD_BUILD_TIMESTAMP="2026-01-01"
make -s KCONFIG_ALLCONFIG="$here/macos/linux.config" allnoconfig
missing=0
while read -r line; do
    grep -qxF "$line" .config || { echo "linux.config: $line is not in what came of it" >&2; missing=1; }
done < <(grep '^CONFIG_' "$here/macos/linux.config")
[ $missing = 0 ]
make -s -j"$(nproc)" Image
cat arch/arm64/boot/Image >"$here/build/macos/linux"  # cat: a copy with holes fails in the shared folder
cat .config >"$here/build/macos/linux.config"
ls -l "$here/build/macos/linux"
