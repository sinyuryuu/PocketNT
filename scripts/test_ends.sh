#!/usr/bin/env bash
# Ends one process of a running session from outside, as Android does without memory, and counts what is left of the session.
#
#   scripts/test_ends.sh      on a connected device, with the kernel and the root of scripts/test_device.sh (PNT_DIR)
set -euo pipefail
PNT_DIR=${PNT_DIR:-/data/local/tmp/pnt}
fail=0
for what in host zygote first; do
    left=$(adb shell "cd $PNT_DIR
        ours() { for p in \$(pidof pocketnt); do case \"\$(readlink /proc/\$p/exe)\" in $PNT_DIR/pocketnt*) echo \$p;; esac; done; }
        parent() { sed -n 's/^PPid:[^0-9]*//p' /proc/\$1/status; }
        ./pocketnt --root rootfs notepad.exe </dev/null >/dev/null 2>&1 &
        sleep 10
        for p in \$(ours); do [ \"\$(cat /proc/\$p/comm)\" = zygote ] && zygote=\$p; done
        first=\$(parent \$zygote)
        for p in \$(ours); do grep -q -e --system /proc/\$p/cmdline && host=\$(parent \$p); done
        kill -9 \$$what
        sleep 3
        ours | wc -l
        for p in \$(ours); do kill -9 \$p; done" </dev/null 2>/dev/null | tr -d '\r ' | tail -1)
    if [ "$left" = 0 ]; then echo "ok   $what"; else echo "FAIL $what: $left processes are left"; fail=1; fi
done
exit $fail
