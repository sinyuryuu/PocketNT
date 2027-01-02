#!/usr/bin/env bash
# A USB stick that is taken out while a Windows program uses it, and put in again: Windows goes on, and the drive comes and goes.
#
#   ANDROID_SERIAL=... PNT_DIR=/data/local/tmp/pnt scripts/test_usb.sh
#
# Run scripts/test_device.sh first, which puts the kernel and the Windows files there. The stick is Android's own virtual one (sm
# set-virtual-disk), 512 MB in the phone's storage, which is taken away again at the end.
set -euo pipefail
cd "$(dirname "$0")/.."
PNT_DIR=${PNT_DIR:-/data/local/tmp/pnt}
on() { adb shell "$@" </dev/null | tr -d '\r'; }
until_there() { for _ in $(seq 60); do [ -n "$(on "$1")" ] && return; sleep 0.5; done; echo "nothing from: $1"; exit 1; }

[ -z "$(on 'sm list-disks')" ] || { echo "there is a disk in the phone already: take it out"; exit 1; }
trap 'on "sm set-virtual-disk false"; rm -f "$out"' EXIT
out=$(mktemp)
on "sm set-virtual-disk true"
until_there "sm list-disks"
on "sm partition $(on 'sm list-disks') public"
until_there "sm list-volumes public | grep mounted"
read -r volume _ id <<<"$(on 'sm list-volumes public')"
adb push -q tests/usb.cmd "$PNT_DIR/rootfs/t/"
on "cd $PNT_DIR && rm -rf cardU rootfs/t/usb.now && mkdir cardU && ln -s /storage/$id cardU/at && echo Stick >cardU/label"
on "cd $PNT_DIR && timeout 110 ./pocketnt --root rootfs --card G=$PNT_DIR/cardU cmd.exe /c C:\\\\t\\\\usb.cmd; echo \"[exit \$?]\"" >"$out" 2>&1 &
until_there "cat $PNT_DIR/rootfs/t/usb.now 2>/dev/null"
on "mv $PNT_DIR/cardU/at $PNT_DIR/cardU/gone; sm unmount $volume"  # the app hears of it before, and does the same
sleep 6
on "sm mount $volume; ln -s /storage/$id $PNT_DIR/cardU/at"
wait $!
diff -u tests/usb.expected "$out" && echo "ok   usb"
