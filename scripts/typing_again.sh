#!/usr/bin/env bash
# Tests the window of PocketNT on Linux (linux/desktop): scripts/test_linux_app.sh DIR [tests]
# DIR has pocketnt-desktop, pocketnt and a Windows, rootfs, in which files are left over. Needs no screen: Xvfb is one, or with WAYLAND=1
# Weston. The program is told what to do through its input (test_line in linux/desktop/main.cpp). KEEP=DIR keeps the pictures.
set -uo pipefail
dir=$(cd "${1:?the folder with pocketnt-desktop}" && pwd)
shift
work=$(mktemp -d)
export POCKETNT_APP_TEST=1 XDG_STATE_HOME=$work/state SDL_RENDER_DRIVER=${SDL_RENDER_DRIVER:-software}
! pgrep -af "$dir/rootfs" || { echo "a Windows of this folder already runs" >&2; exit 2; }
pid= screen= passed=0 failed=0 slow=${SLOW:-1}
clean() {
    [ -z "$pid" ] || kill "$pid" 2>/dev/null
    [ -z "$screen" ] || kill "$screen" 2>/dev/null
    rm -rf "$work"
}
trap clean EXIT
if [ -n "${WAYLAND:-}" ]; then
    export XDG_RUNTIME_DIR=$work/run WAYLAND_DISPLAY=pnt SDL_VIDEO_DRIVER=wayland
    mkdir -m 700 "$XDG_RUNTIME_DIR"
    weston --backend=headless-backend.so --width=2000 --height=1400 --socket=pnt --idle-time=0 >"$work/screen.txt" 2>&1 &
    screen=$!
    for ((i = 0; i < 600; i++)); do [ -S "$XDG_RUNTIME_DIR/pnt" ] && break; sleep 0.1; done
    [ -S "$XDG_RUNTIME_DIR/pnt" ] || { echo "Weston did not start:" >&2; cat "$work/screen.txt" >&2; exit 2; }
else
    export SDL_VIDEO_DRIVER=x11
    exec 8>"$work/number.txt"
    Xvfb -displayfd 8 -screen 0 2000x1400x24 -nolisten tcp >"$work/screen.txt" 2>&1 &
    screen=$!
    for ((i = 0; i < 600; i++)); do [ -s "$work/number.txt" ] && break; sleep 0.1; done  # slow the first time on a new machine
    [ -s "$work/number.txt" ] || { echo "Xvfb did not start:" >&2; cat "$work/screen.txt" >&2; exit 2; }
    DISPLAY=:$(cat "$work/number.txt")
    export DISPLAY
fi
start() {
    rm -f "$work/in"; mkfifo "$work/in"
    "$dir/pocketnt-desktop" "$@" <"$work/in" >"$work/out" 2>"$work/err" &
    pid=$!
    exec 7>"$work/in"
    until_line '^< h 1' 60
}
tell() { printf "%s\n" "$*" >&7; }
until_line() {  # pattern, seconds
    for ((i = 0; i < ${2:-15} * 10 * slow; i++)); do grep -q -- "$1" "$work/out" && return; sleep 0.1; done
    echo "   not seen: $1"
    return 1
}
rest() { sleep "$(awk "BEGIN { print $1 * $slow }")"; }
ends() {  # within so many seconds, and nothing of it still runs
    exec 7>&-
    for ((i = 0; i < ${1:-15} * 10 * slow; i++)); do
        kill -0 "$pid" 2>/dev/null || {
            wait "$pid"; local r=$?; pid=
            [ $r = 0 ] || echo "   it ended with $r"
            for ((i = 0; i < 50; i++)); do pgrep -f "$dir/rootfs" >/dev/null || return $r; sleep 0.1; done
            echo "   something still runs"; pgrep -af "$dir/rootfs" | head -3
            return 1
        }
        sleep 0.1
    done
    echo "   it has not ended"
    kill "$pid"; wait "$pid" 2>/dev/null; pid=
    return 1
}
text_of() { tr -d '\r' <"$dir/rootfs/$1"; }
notepad() { tell run notepad.exe; until_line 'notepad.exe.*Notepad' && until_line '^< i [1-9]'; }
save_as() {  # through Notepad's dialog
    rm -f "$dir/rootfs/$1"
    tell key 22 64  # Ctrl+S
    rest 3; tell "text C:\\$1"; rest 0.5; tell key 40 0; rest 1.5
}

explorer() {  # the desktop, Explorer, and the end
    start && tell run explorer.exe && until_line 'explorer.exe.*File Explorer' 20 && rest 3 && ! grep -q '^< - ' "$work/out" && tell "save $work/explorer.png" && tell "window $work/window.png" &&
        until_line '^window ok' && tell quit && ends 20
}
typing() {  # keys, text of an input method, and what the shutdown does with what is not saved
    start && notepad || return
    tell key 11 1; tell key 12 0
    tell mark ni; rest 0.3; tell "window $work/mark.png"; tell "text  你好"
    save_as t.txt && tell quit && ends 20 && [ "$(text_of t.txt)" = "Hi 你好" ]
}
asks() {  # Windows does not end while a program asks
    start && notepad || return
    tell text unsaved; rest 0.5; tell quit; rest 4
    kill -0 "$pid" && tell key 41 0 && rest 1 && kill -0 "$pid" || return
    save_as u.txt; sleep 11; tell quit
    ends 20 && [ "$(text_of u.txt)" = unsaved ]
}
clipboard() {  # both ways
    start && notepad && tell 'copy one \ two|three ü 你好' && tell front && rest 0.5 && tell key 25 64 && rest 1 || return
    tell copy none; tell key 4 64; rest 0.3; tell key 6 64; rest 1.5
    tell paste && until_line '^clipboard one \\ two|three ü 你好$' 3 || return
    tell key 29 64; rest 0.5; save_as c.txt; tell quit; ends 20
}
size() {  # the desktop has the size of the window, also after nobody has seen it for a while
    start && tell size 1000 700 && until_line '^< k 0 0 1000 700' && tell seen 0 && rest 1 && tell size 900 650 && tell seen 1 && until_line '^< k 0 0 900 650' &&
        rest 1 && tell "save $work/size.png" && until_line 'save ok 900 650' && tell quit && ends 20
}
restart() {  # from Start: the window stays, with a new session
    start && tell "run pntshell.exe|restart" && until_line '^< x 1' 20 || return
    for ((i = 0; i < 300 * slow; i++)); do [ "$(grep -c '^< h 1' "$work/out")" = 2 ] && break; sleep 0.1; done
    notepad && tell quit && ends 20
}
menu() {  # the button with the three lines in the taskbar opens one of the window's own, and its last row ends Windows
    start && until_line '^< s taskbar [1-9]' 30 && rest 1 && tell size 1280 800 && rest 4 || return
    local at; at=$(grep '^< s taskbar [1-9]' "$work/out" | tail -1 | cut -d' ' -f4)
    tell click $((at * 1280 / 1000)) 780 && until_line '^< s menu' && rest 0.5 && tell "window $work/menu.png" && until_line '^window ok' &&
        tell choose 4 && until_line '^menu 4$' && ends 20
}
opens() {  # a file of Linux, and a second one while it runs
    printf '@echo opened> C:\\opened.txt\r\n' >"$work/a b.cmd"; printf '@echo twice> C:\\twice.txt\r\n' >"$work/two.cmd"
    rm -f "$dir"/rootfs/{opened,twice}.txt
    start "$work/a b.cmd" && rest 4 && "$dir/pocketnt-desktop" "$work/two.cmd" && rest 4 && tell quit && ends 20 && [ "$(text_of opened.txt)$(text_of twice.txt)" = openedtwice ]
}
killed() {  # nothing of Windows stays when the window's program is ended from outside
    start && kill -9 "$pid" && wait "$pid" 2>/dev/null; pid=
    exec 7>&-
    for ((i = 0; i < 100; i++)); do pgrep -f "$dir/rootfs" >/dev/null || return 0; sleep 0.1; done
    pgrep -af "$dir/rootfs" | head -3
    return 1
}

updates() {  # one that is newer is told of, once a day; the same version and an older one are not
    local v state=$XDG_STATE_HOME/pocketnt
    for v in 99.0 "$("$dir/pocketnt-desktop" --version | cut -d' ' -f2)" 0.3.10; do
        rm -f "$state/looked-for-updates"
        export POCKETNT_PRETEND_LATEST=$v
        start && rest 1 || return
        if [ "$v" = 99.0 ]; then until_line '^new version 99.0$' || return; elif grep '^new version' "$work/out"; then return 1; fi
        tell quit; ends 20 || return
    done
    export POCKETNT_PRETEND_LATEST=99.0
    start && rest 1 && ! grep '^new version' "$work/out" && tell quit && ends 20 || return  # asked a moment ago
    rm -f "$state/looked-for-updates"; "$dir/pocketnt-desktop" --no-updates >/dev/null
    start && rest 1 && ! grep '^new version' "$work/out" && tell quit && ends 20 || return
    "$dir/pocketnt-desktop" --updates >/dev/null; unset POCKETNT_PRETEND_LATEST
}


# ---- only here: `typing` TIMES times, with a picture and what is known if Windows does not end, and no wait without an end ----
ms() { echo $(($(date +%s%N) / 1000000)); }
good=0 hung=0 other=0
for ((n = 1; n <= ${TIMES:-10}; n++)); do
    from=$(ms)
    if ! { start && notepad; }; then
        echo "$NAME $n: did not start"; ((other++)); cp "$work/out" "$KEEP/$NAME-$n-start.txt"
    else
        up=$(($(ms) - from))
        tell key 11 1; tell key 12 0
        tell mark ni; rest 0.3; tell "window $work/mark.png"; tell "text  你好"
        rm -f "$dir/rootfs/t.txt"
        tell key 22 64; rest 3; tell "save $work/dialog.png"; tell "text C:\\t.txt"; rest 0.5; tell key 40 0; rest 1.5
        tell "save $work/after.png"; rest 0.2
        saved=no; [ -e "$dir/rootfs/t.txt" ] && saved="$(text_of t.txt)"
        quit=$(ms); tell quit; ended=
        for ((i = 0; i < 200; i++)); do kill -0 "$pid" 2>/dev/null || { ended=$(($(ms) - quit)); break; }; sleep 0.1; done
        if [ -n "$ended" ] && [ "$saved" = "Hi 你好" ]; then ((good++)); echo "$NAME $n: ok, up after $up ms, ended after $ended ms"
        else
            if [ -z "$ended" ]; then ((hung++)); else ((other++)); fi
            echo "$NAME $n: NOT RIGHT: up after $up ms, saved: $saved, ended after: ${ended:-never}; load $(cut -d' ' -f1-3 /proc/loadavg)"
            [ -n "$ended" ] || { tell "save $work/end.png"; rest 1; pgrep -af "$dir/rootfs|pocketnt" | cut -c1-200; }
            for p in dialog after end; do [ -e "$work/$p.png" ] && cp "$work/$p.png" "$KEEP/$NAME-$n-$p.png"; done
            cp "$work/out" "$KEEP/$NAME-$n.txt"; cp "$work/err" "$KEEP/$NAME-$n-err.txt"
        fi
    fi
    exec 7>&-
    [ -z "$pid" ] || { kill -9 "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; }
    pid=
    for ((i = 0; i < 100; i++)); do pgrep -f "$dir/rootfs" >/dev/null || break; sleep 0.1; done
    rm -f "$work"/*.png
done
echo "$NAME: $good good, $hung did not end, $other something else"
