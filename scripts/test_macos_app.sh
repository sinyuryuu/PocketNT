#!/usr/bin/env bash
# Tests PocketNT.app on a Mac (docs/macos.md), after scripts/pack_macos.sh: scripts/test_macos_app.sh WINDOWS.IMG [tests]
# It works on copies of that disk, which take no room and are deleted afterwards; nothing may use the disk itself meanwhile. The app is told
# what to do through its input (test: in macos/app/main.m); its window stays behind the others and has a clipboard of its own. KEEP=DIR keeps the pictures.
set -uo pipefail
cd "$(dirname "$0")/.."
disk=${1:?the disk with Windows}
shift
app=$PWD/build/PocketNT.app command=$PWD/build/PocketNT.app/Contents/Resources/pocketnt/pocketnt
work=$(mktemp -d "$(cd "$(dirname "$disk")" && pwd)/apptest.XXXXXX")
export POCKETNT_IDLE=5 POCKETNT_APP_TEST=1
pid= passed=0 failed=0
clean() {
    [ -z "$pid" ] || kill "$pid" 2>/dev/null
    for d in "$work"/*.img; do [ -f "$d" ] && "$command" --disk "$d" --stop; done
    rm -rf "$work"
}
trap clean EXIT
start() {  # a new copy of the disk, unless it is to go on with the last one
    [ "${1:-}" = again ] || { rm -f "$work/w.img"; cp -c "$disk" "$work/w.img"; cp "$app/Contents/Resources/pocketnt/version" "$work/w.img.version"; }
    rm -f "$work/in"; mkfifo "$work/in"
    POCKETNT_DISK=$work/w.img "$app/Contents/MacOS/PocketNT" <"$work/in" >"$work/out" 2>"$work/err" &
    pid=$!
    exec 7>"$work/in"
    until_line '^< h 1' 40
}
tell() { printf "%s\n" "$*" >&7; }
until_line() {  # pattern, seconds
    for ((i = 0; i < ${2:-15} * 10; i++)); do grep -q -- "$1" "$work/out" && return; sleep 0.1; done
    echo "   not seen: $1"
    return 1
}
ends() {  # within so many seconds
    exec 7>&-
    for ((i = 0; i < ${1:-15} * 10; i++)); do kill -0 "$pid" 2>/dev/null || { wait "$pid"; local r=$?; pid=; return $r; }; sleep 0.1; done
    echo "   it has not ended"
    kill "$pid"; wait "$pid" 2>/dev/null; pid=
    return 1
}
now_in() { "$command" --disk "$work/w.img" cmd.exe /c "$1" </dev/null 2>&1 | tr -d '\r'; }
notepad() { tell run notepad.exe; until_line 'notepad.exe.*Notepad' && until_line '^< i [1-9]'; }
save_as() {  # through Notepad's dialog
    tell key 1 1048576 s
    sleep 3; tell "type $1" && sleep 0.5 && tell send k 13 1 && tell send k 13 0 && sleep 1.5
}

explorer() {  # the desktop, Explorer, and the end
    start && tell run explorer.exe && until_line 'explorer.exe.*File Explorer' 20 && sleep 3 && ! grep -q '^< - ' "$work/out" && tell quit && ends 20
}
typing() {  # keys, text of an input method, and what the shutdown does with what is not saved
    start && notepad || return
    tell key 4 131072 H; tell key 34 0 i
    tell key 37 524352 @; tell key 94 0 _  # the right Option key, and a key that only Japanese keyboards have
    tell mark ni; tell "type  你好"
    save_as 'C:\t.txt' && tell quit && ends 20 && [ "$(now_in 'type C:\t.txt')" = "Hi@_ 你好" ]
}
asks() {  # Windows does not end while a program asks
    start && notepad || return
    tell type unsaved; sleep 0.5; tell quit; sleep 4
    kill -0 "$pid" && tell send k 27 1 && tell send k 27 0 && sleep 1 && kill -0 "$pid" || return
    save_as 'C:\u.txt'; sleep 11; tell quit
    ends 20 && [ "$(now_in 'type C:\u.txt')" = unsaved ]
}
clipboard() {  # both ways, with one that only the test has
    start && notepad && tell 'copy one \ two|three ü 你好' && tell front && sleep 0.5 && tell key 9 1048576 v && sleep 1 || return
    tell copy none; tell key 0 1048576 a; sleep 0.3; tell key 8 1048576 c; sleep 1.5
    tell paste && until_line '^clipboard one \\ two|three ü 你好$' 3 || return
    tell key 6 1048576 z; sleep 0.5; save_as 'C:\c.txt'; tell quit; ends 20
}
files() {  # copied in the Finder, pasted in File Explorer: a file, a folder, and a file whose name Windows cannot have
    mkdir -p "$work/from/folder"; echo one >"$work/from/one-ü-你好.txt"; echo two >"$work/from/folder/two.txt"; echo three >"$work/from/3: what?.txt"
    start && now_in 'md C:\t' && tell 'run explorer.exe|C:\t' && until_line 'explorer.exe.*	t$' 20 && sleep 3 || return
    tell "files $work/from/one-ü-你好.txt|$work/from/folder|$work/from/3: what?.txt"; tell front; sleep 0.5; tell key 9 1048576 v; sleep 4
    [ "$(now_in 'type C:\t\one-ü-你好.txt C:\t\folder\two.txt C:\t\3*.txt 2>nul')" = "one
two
three" ] && tell quit && ends 20
}
ansi() {  # text of a program without Unicode, in the code page of this Windows: of these letters those that it has
    cat >"$work/ansi.ps1" <<'END'
Add-Type -AssemblyName System.Windows.Forms
$a = [Text.Encoding]::Default; $t = 'ansi '
foreach ($c in 0xE9, 0x4F60, 0x597D, 0x42F, 0x3A9, 0xE01) { if ($a.GetString($a.GetBytes([string][char]$c)) -ceq [char]$c) { $t += [char]$c } }
$d = New-Object Windows.Forms.DataObject
$d.SetData('Text', $false, $t)
[Windows.Forms.Clipboard]::SetDataObject($d, $true)
[IO.File]::WriteAllText("$PSScriptRoot\ansi.txt", $t)
END
    start && tell copy none && tell front && tell "run powershell.exe|-Sta|-ExecutionPolicy|Bypass|-File|Z:${work//\//\\}\\ansi.ps1" || return
    for ((i = 0; i < 200; i++)); do [ -s "$work/ansi.txt" ] && break; sleep 0.1; done
    sleep 1; tell paste && until_line '^clipboard ansi ' 3 && grep -qxF "clipboard $(cat "$work/ansi.txt")" "$work/out" || { grep '^clipboard' "$work/out"; cat "$work/ansi.txt"; return 1; }
    tell quit; ends 20
}
styled() {  # text of the Mac keeps its fonts when Windows has had it, too
    start && notepad && tell styled bold text && tell front && sleep 1 && tell types && until_line '^types .*public.rtf' 3 && tell key 9 1048576 v && sleep 1 || return
    save_as 'C:\b.txt'; tell quit; ends 20 && [ "$(now_in 'type C:\b.txt')" = "bold text" ]
}
pasted() {  # files that are copied in Explorer, on C: and on Z:, as the Finder gets them
    local f
    printf '@md C:\\out\\in\r\n@echo one> "C:\\out\\a b.txt"\r\n@echo two> C:\\out\\in\\c.txt\r\n@echo ok> "Z:%s\\made"\r\n' "${work//\//\\}" >"$work/out.cmd"
    mkdir -p "$work/there" && echo three >"$work/there/ü 你好.txt"
    start && tell front && tell "run cmd.exe|/c|Z:${work//\//\\}\\out.cmd" || return
    for ((i = 0; i < 100; i++)); do [ -e "$work/made" ] && break; sleep 0.1; done
    for f in 'C:\out' "Z:${work//\//\\}\\there"; do
        tell "run explorer.exe|$f" && until_line "explorer.exe.*${f##*\\}\$" 20 && sleep 3
        tell key 0 1048576 a; sleep 0.5; tell key 8 1048576 c
        until_line "^< P .*${f##*\\}" 10 && tell pasted && until_line '^files ' 10 || return
    done
    f=$(sed -n 's/^file //p' "$work/out")
    [ "$(grep -c . <<<"$f")" = 3 ] && [ "$(while read -r f; do [ -d "$f" ] && cat "$f/c.txt" || cat "$f"; done <<<"$f" | tr -d '\r' | sort | xargs)" = "one three two" ] && tell quit && ends 20
}
responds() {  # the window does, while another program waits for a large file of C: that it pastes
    local name n
    printf '@md C:\\big\r\n@fsutil file createnew C:\\big\\one.bin 1000000000\r\n@echo ok> "Z:%s\\made"\r\n' "${work//\//\\}" >"$work/out.cmd"
    rm -f "$work/made"; start && tell front && tell "run cmd.exe|/c|Z:${work//\//\\}\\out.cmd" && tell pasted && until_line '^files ' || return
    name=$(sed -n 's/^files //p' "$work/out")
    for ((i = 0; i < 100; i++)); do [ -e "$work/made" ] && break; sleep 0.1; done
    tell 'run explorer.exe|C:\big' && until_line 'explorer.exe.*big$' 20 && sleep 3
    tell key 0 1048576 a; sleep 0.5; tell key 8 1048576 c; until_line '^< P .*big' 10 || return
    osascript -l JavaScript -e "ObjC.import('AppKit'); $.NSPasteboard.pasteboardWithName('$name').stringForType('public.file-url').js" >"$work/pasted" 2>&1 &
    local reader=$!
    sleep 0.4; n=$(grep -c '^types' "$work/out")
    for ((i = 0; i < 5; i++)); do tell types; sleep 0.05; done
    kill -0 "$reader" || { echo "   it was too quick"; return 1; }
    n=$(($(grep -c '^types' "$work/out") - n))
    wait "$reader"; grep -q 'one.bin' "$work/pasted" && [ "$n" -ge 3 ] && tell quit && ends 20
}
dropped() {  # files that are dragged from the Finder to the desktop of Windows, in one go and after they have left the window once
    mkdir -p "$work/folder" && echo four >"$work/folder/c.txt" && echo five >"$work/b.txt"
    start && sleep 2 && tell "drag 900 500 $work/folder|$work/b.txt" && until_line '^< s carried 1 1' && tell dragout 900 10 && sleep 1 &&
        tell "drag 900 500 $work/folder|$work/b.txt" && tell drop 1200 900 && until_line '^< s carried 2 1' && sleep 4 && tell quit && ends 20 || return
    [ "$(now_in 'cd /d %USERPROFILE%\Desktop & type b.txt & type folder\c.txt' | xargs)" = "five four" ] && [ -e "$work/b.txt" ] && [ -e "$work/folder/c.txt" ]
}
handed() {  # files on C: that a program drags out of the window, as the Finder gets them; text that is selected there is none of its business
    local z=Z:${work//\//\\}
    printf '@md C:\\out\\in\r\n@echo one> "C:\\out\\a b.txt"\r\n@echo two> C:\\out\\in\\c.txt\r\n@echo ok> "%s\\made"\r\n' "$z" >"$work/out.cmd"
    printf 'C:\\out\\a b.txt\nC:\\out\\in' | iconv -f UTF-8 -t UTF-16LE >"$work/list"
    rm -f "$work/made"; mkdir -p "$work/to"
    start && sleep 1 && tell "run cmd.exe|/c|$z\\out.cmd" || return
    for ((i = 0; i < 100; i++)); do [ -e "$work/made" ] && break; sleep 0.1; done
    tell "hand $work/to" && until_line '^< s handed 1 0' 5 || return
    tell "run pntshell.exe|carry|9|$z\\list" && until_line '^< s carried 9' || return
    tell send m 900 500 1; sleep 0.3; tell send m 0 500 1; tell "hand $work/to"
    for ((i = 0; i < 50; i++)); do tell send m 0 $((500 + i % 3)) 1; grep -q '^given all' "$work/out" && break; sleep 0.1; done
    until_line '^given all' 1 && [ "$(cat "$work/to/a b.txt" "$work/to/in/c.txt" | tr -d '\r' | xargs)" = "one two" ] && tell quit && ends 20 || return
    [ "$(now_in 'type C:\out\in\c.txt')" = two ]
}
size() {  # the desktop has the size of the window, also after nobody has seen it for a while
    start && tell size 1000 700 && until_line '^< k 0 0 2000 1400' && tell seen 0 && sleep 1 && tell size 900 650 && tell seen 1 && until_line '^< k 0 0 1800 1300' &&
        sleep 1 && tell save "$work/size.png" && until_line 'save ok' && [ "$(sips -g pixelWidth -g pixelHeight "$work/size.png" | awk '/pixel/ { print $2 }' | xargs)" = "1800 1300" ] && tell quit && ends 20
}
restart() {  # from Start: the app stays, with a new session
    start && tell "run pntshell.exe|restart" && until_line '^< x 1' 20 && sleep 8 && [ "$(grep -c '^< h 1' "$work/out")" = 2 ] || return
    notepad && tell quit && ends 20
}
half() {  # text with half of an emoji, where a program has cut it
    printf 'Add-Type -AssemblyName System.Windows.Forms; [Windows.Forms.Clipboard]::SetText("half " + [char]0xD83D + " end")\r\n' >"$work/half.ps1"
    start && tell copy none && tell front && tell "run powershell.exe|-Sta|-ExecutionPolicy|Bypass|-File|Z:${work//\//\\}\\half.ps1" && until_line '^< p half' 20 &&
        tell paste && until_line '^clipboard half � end$' 3 && tell quit && ends 20
}
long() {  # two million letters, both ways
    local text
    cat >"$work/long.ps1" <<'END'
Add-Type -AssemblyName System.Windows.Forms
$got = [Windows.Forms.Clipboard]::GetText()
[Windows.Forms.Clipboard]::SetText('back ' + $got)
END
    text=$(printf '%02000000d' 7)
    start && tell "copy $text" && tell front && tell "run powershell.exe|-Sta|-ExecutionPolicy|Bypass|-File|Z:${work//\//\\}\\long.ps1" && until_line '^< p back 0' 20 &&
        tell paste && until_line '^clipboard back 0' 5 && [ "$(grep '^clipboard back 0' "$work/out")" = "clipboard back $text" ] && tell quit && ends 20
}
opens() {  # a file of the Mac
    printf '@echo opened> C:\\opened.txt\r\n' >"$work/a b.cmd"
    start && tell "run pntshell.exe|open|Z:${work//\//\\}\\a b.cmd" && sleep 4 && tell quit && ends 20 && [ "$(now_in 'type C:\opened.txt')" = opened ]
}

pointer() {  # one that a program brings itself: in the Registry Editor, over the line between its two halves
    start && tell size 1000 600 && tell run regedit.exe && until_line '^< n [1-9]' && sleep 3 || return
    for ((x = 100; x < 900; x += 4)); do tell send m $x 300 0; sleep 0.03; ! grep -q '^< r ' "$work/out" || break; done
    sleep 0.3; tell pointer; until_line '^pointer 32 x 32 at 1[4-6] 1[1-3]' && tell quit && ends 20
}
sleeps() {  # as after the Mac has slept: nothing has run for a minute, and the machine's clock is an hour late
    printf '@echo off\r\n:a\r\necho %%time%%> C:\\now.txt\r\nping -n 2 127.0.0.1 >nul\r\ngoto a\r\n' >"$work/clock.cmd"
    start && notepad && tell "run cmd.exe|/c|Z:${work//\//\\}\\clock.cmd" && tell type before && sleep 2 && tell late 3600 && sleep 3 || return
    local all early late
    all="$pid $(pgrep -f "$work" | xargs)"  # the app, the machine, its network and its GPU
    kill -STOP $all; sleep "${ASLEEP:-60}"; kill -CONT $all
    early=$(date +%s); tell woken; sleep 4
    tell front; tell "run notepad.exe"; sleep 3; tell save "$work/sleeps.png"
    until_line 'save ok' && ! grep -q '^< [-x] ' "$work/out" && late=$(now_in 'type C:\now.txt' | cut -d. -f1 | xargs) || return
    late=$(date -j -f %H:%M:%S "$late" +%s) && [ $((late - early)) -ge 0 ] && [ $((late - early)) -le 20 ] || { echo "   the time there: $late, here $early"; return 1; }
    exec 7>&-; kill "$pid"; wait "$pid" 2>/dev/null; pid=
}

updates() {  # one that is newer is told of, not the same version
    export POCKETNT_PRETEND_LATEST=99.0
    start && until_line '^new version 99.0$' && tell quit && ends 20 || return
    POCKETNT_PRETEND_LATEST=$(plutil -extract CFBundleShortVersionString raw "$app/Contents/Info.plist")
    start again && sleep 1 && ! grep '^new version' "$work/out" && tell quit && ends 20 || return
    unset POCKETNT_PRETEND_LATEST
}

[ $# -gt 0 ] || set -- explorer explorer explorer explorer explorer typing asks clipboard files ansi half long styled pasted responds dropped handed size restart opens pointer updates sleeps
for t; do
    from=$SECONDS
    if $t; then echo "ok   $t ($((SECONDS - from)) s)"; ((passed++)); else
        echo "FAIL $t"; ((failed++)); [ -z "${KEEP:-}" ] || cp "$work/out" "$KEEP/$t.txt"; tail -5 "$work/out" | cut -c1-150; tail -3 "$work/err"
        [ -z "$pid" ] || { tell save "$work/$t.png"; sleep 0.5; exec 7>&-; kill "$pid"; wait "$pid" 2>/dev/null; pid=; }
    fi
    "$command" --disk "$work/w.img" --stop
    [ -z "${KEEP:-}" ] || cp "$work"/*.png "$KEEP/" 2>/dev/null
done
echo "$passed passed, $failed failed"
[ $failed = 0 ]
