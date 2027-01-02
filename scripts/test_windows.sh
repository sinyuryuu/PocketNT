#!/usr/bin/env bash
# Runs the guest tests on a real Windows, in Git's bash, and says where it answers otherwise than tests/guest/<name>.expected, which was
# recorded from PocketNT. GitHub does this on its Windows 11 for Arm (.github/workflows/windows.yml).
#
#   OUT=DIR scripts/test_windows.sh [tests]     DIR gets NAME.out and NAME.diff of each, and summary.txt
#   PART=3/10 scripts/test_windows.sh           only the third tenth of them: one that takes the computer down loses no others
#
# A difference is not always a fault: many tests are about PocketNT's own desktop, its drivers, or a phone's screen.
# tests/guest/windows.txt names those, each with the reason.
set -uo pipefail
cd "$(dirname "$0")/.."
OUT=${OUT:-build/windows}
mkdir -p "$OUT" /c/t build/guest
OUT=$(cd "$OUT" && pwd)
names=("$@")
if [ ${#names[@]} -eq 0 ]; then
    for f in tests/guest/*.expected; do
        n=$(basename "$f" .expected)
        grep -qE "^$n( |$)" tests/guest/windows.txt || names+=("$n")
    done
fi
if [ -n "${PART:-}" ]; then
    each=$(((${#names[@]} + ${PART#*/} - 1) / ${PART#*/}))
    names=("${names[@]:(${PART%/*} - 1) * each:each}")
    echo "part $PART: ${names[*]}"
fi
cp tests/guest/*.cmd /c/t/
for f in tests/guest/*; do  # what the tests read
    case $f in *.cmd | *.expected | */windows.txt) ;; *) [ -f "$f" ] && cp "$f" /c/t/ ;; esac
done

# The programs: the same lines as in test_device.sh, of which each says what its program is linked with.
cpu=aarch64 dir=build/guest
[ "$(uname -m)" = x86_64 ] && [ "${PROCESSOR_ARCHITEW6432:-$PROCESSOR_ARCHITECTURE}" != ARM64 ] && cpu=x86_64
jobs_at_once=4
guest() {
    local name=$1 src=tests/guest/src/$1.cpp target=$cpu
    shift
    while [ "$(jobs -rp | wc -l)" -ge $jobs_at_once ]; do sleep 0.2; done
    python -m ziglang c++ -target "$target-windows-gnu" -O1 -s -w -fno-exceptions -fno-rtti "$src" "$@" -o "/c/t/$name.exe" 2>"$OUT/$name.build" &
}
while IFS= read -r line; do eval "${line%%#*}"; done < <(grep -E '^    (cpu=[a-z0-9_]+ dir=[^ ]+ )?guest [a-z0-9_]+' scripts/test_device.sh)
wait
find "$OUT" -name '*.build' -size 0 -delete

same=0 other=0
: >"$OUT/summary.txt"
for n in "${names[@]}"; do
    # Windows' own find and sort, and not Git's.
    timeout -k 5 60 env PATH="/c/Windows/System32:/c/Windows:$PATH" cmd.exe //c "C:\\t\\$n.cmd" >"$OUT/$n.raw" 2>&1 </dev/null
    code=$?
    { tr -d '\r' <"$OUT/$n.raw"; echo "[exit $code]"; } >"$OUT/$n.out"
    rm "$OUT/$n.raw"
    if diff -a -u --strip-trailing-cr "tests/guest/$n.expected" "$OUT/$n.out" >"$OUT/$n.diff"; then
        same=$((same + 1))
        echo "same   $n" | tee -a "$OUT/summary.txt"
        rm "$OUT/$n.diff"
    else
        other=$((other + 1))
        echo "OTHER  $n ($(grep -c '^-[^-]' "$OUT/$n.diff") lines of $(wc -l <"tests/guest/$n.expected"))$([ -s "$OUT/$n.build" ] && echo ", not built")$([ $code = 124 ] && echo ", no end")" | tee -a "$OUT/summary.txt"
    fi
done
echo "$same the same, $other otherwise" | tee -a "$OUT/summary.txt"
