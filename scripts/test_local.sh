#!/usr/bin/env bash
# Runs the guest tests without a phone, on a computer with Linux, ARM64 or x64: the kernel is one static program that needs
# nothing of Android. GitHub does this for every pull request (.github/workflows/build.yml).
#
#   PNT_DIR=DIR scripts/test_local.sh [tests]     DIR holds pocketnt and rootfs/, which pntsetup makes
#
# It needs what a phone has: the time zones (scripts/local/tzdata.py), "sudo sysctl kernel.yama.ptrace_scope=0", without
# which no program starts another, and for the test of priorities "sudo prlimit --pid $$ --nice=40".
#
# Left out is what needs Android itself: its video decoders, its cameras, and a network that answers pings. What needs a GPU or sound runs with
# GPU=NAME, when the programs of linux/build_desktop.sh are beside pocketnt: with a Vulkan device whose name has that in it, such as
# llvmpipe, the one of Mesa that is only a program.
set -euo pipefail
cd "$(dirname "$0")/.."
: "${PNT_DIR:?the directory with pocketnt and rootfs}"
names=("$@")
if [ ${#names[@]} -eq 0 ]; then
    for f in tests/guest/*.expected; do
        n=$(basename "$f" .expected)
        case $n in
            video | network | camera) ;;
            vk_chosen) ;;  # only Android has another driver to choose
            pace_gpu | ahead) ;;  # how fast a phone's is
            gpu | graphics | direct3d | crossshare | sound | loopback | vk_smoke | vk_objects | vk_draw) [ -z "${GPU:-}" ] || names+=("$n") ;;
            imagecow | imagezero) [ -z "${X86:-}" ] || names+=("$n") ;;  # PE32 image data
            # Not right yet in PocketNT for x64, each the same with every change (docs/roadmap.md, 0.6.8). "machine" asks what only Windows for ARM64 has.
            crashlog | debug | limits | machine) [ "$(uname -m)" = x86_64 ] || names+=("$n") ;;
            mpeg) [ -n "${X86:-}" ] || [ "$(uname -m)" = x86_64 ] || names+=("$n") ;;  # only the decoder of Windows for ARM64 does not refuse
            alpcpeersid | atomics | answers | appxgraph | compositionsink | compositorclock | consoleio | ctxwhere | dispmgr | dxgpriority | manufacturing | pointerqpc) [ -n "${X86:-}" ] || names+=("$n") ;;  # these know 64-bit processors, structures and DLLs only
            *) names+=("$n") ;;
        esac
    done
fi
export POCKETNT_NO_COUNTER=1  # nothing may read the cycle counter, which ends some virtual machines (kernel/src/linux.hpp)
[ -z "${GPU:-}" ] || export POCKETNT_GPU=$GPU
export PNT_DIR NO_BUILD=1 PATH="$PWD/scripts/local:$PATH"
exec ./scripts/test_device.sh "${names[@]}"
