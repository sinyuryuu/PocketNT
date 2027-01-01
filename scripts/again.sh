#!/usr/bin/env bash
# again.sh SECONDS NAME: the Wayland part of the Linux check as it is, again and again for that long
set -uo pipefail
good=0 bad=0 end=$((SECONDS + $1)); export WAYLAND=1
while [ $SECONDS -lt $end ]; do
    from=$SECONDS
    if said=$(timeout -k 5 240 ../source/scripts/test_linux_app.sh . explorer typing size 2>&1); then ((good++)); else ((bad++)); echo "---- $2 $((good + bad)), $((SECONDS - from)) s"; echo "$said"; fi
    pkill -9 -f "$PWD/rootfs"; pkill -9 pocketnt; pkill -9 weston; sleep 0.5
done
echo "RESULT $2: $good good, $bad bad"
