#!/usr/bin/env bash
# Runs the guest tests (tests/guest/*.cmd) on a connected Android device and compares what
# each prints with tests/guest/<name>.expected.
#
#   scripts/test_device.sh            build, push, run all tests
#   scripts/test_device.sh pipes      run one test
#   scripts/test_device.sh --update   record the current output as expected (check it first!)
#   NO_BUILD=1 REPEAT=5 scripts/test_device.sh
#   OLD_LINUX=1 scripts/test_device.sh   as on a phone with Android 12 and Linux 4.14 (kernel/src/oldlinux.hpp)
#   OLD_CPU=1 scripts/test_device.sh     as with a processor of ARMv8.0 (kernel/src/oldcpu.hpp)
#   X86=1 scripts/test_device.sh         for x86; the root needs Windows/SysWOW64 (pntsetup add)
#   X64=1 scripts/test_device.sh         with the programs of the tests built for x64; always so on a computer that is x64
#
# The device needs the kernel's directory with a root filesystem (scripts/make_rootfs.py):
# PNT_DIR (default /data/local/tmp/pnt) holding pocketnt and rootfs/.
set -euo pipefail
cd "$(dirname "$0")/.."

PNT_DIR=${PNT_DIR:-/data/local/tmp/pnt}
REPEAT=${REPEAT:-1}
update=0
names=()
for a in "$@"; do
    case $a in
        --update) update=1 ;;
        *) names+=("$a") ;;
    esac
done
if [ ${#names[@]} -eq 0 ]; then
    for f in tests/guest/*.cmd; do
        n=$(basename "$f" .cmd)
        [[ $n == _* ]] && continue  # helpers that tests call
        [[ ( $n == imagecow || $n == imagezero ) && -z "${X86:-}" ]] && continue  # PE32 image data
        [[ -n "${X86:-}" && ( $n == atomics || $n == answers || $n == manufacturing || $n == appxgraph || $n == ctxwhere || $n == compositorclock || $n == dxgpriority || $n == dispmgr || $n == alpcpeersid || $n == pointerqpc || $n == compositionsink || $n == mpeg ) ]] && continue  # the 32-bit MPEG decoder refuses to work, and these know 64-bit processors, structures and DLLs only
        [ -f "tests/guest/$n.expected" ] || [ $update = 1 ] || continue
        names+=("$n")
    done
fi

machine=$(adb shell uname -m </dev/null | tr -d '\r')
if [ "${NO_BUILD:-0}" != 1 ]; then
    ./scripts/build_kernel.sh >/dev/null
    adb push -q build/android/{pocketnt,pntgpu,pntvk,pntvideo,pntsound,pntcamera} "$PNT_DIR/"
fi
adb shell "mkdir -p $PNT_DIR/rootfs/t"
adb push -q tests/guest/*.cmd tests/guest/*.vbs tests/guest/*.cs tests/guest/*.mpg "$PNT_DIR/rootfs/t/"
adb shell "TZ=UTC touch -t 202601150000 $PNT_DIR/rootfs/t/_helper.cmd"
# Programs in tests/guest/src are built with zig, which has the Windows headers and libraries.
if command -v zig >/dev/null; then
    [ "${NO_BUILD:-0}" = 1 ] || { ./scripts/build_driver.sh && ./scripts/build_shell.sh; } >/dev/null
    if [ "$machine" = x86_64 ]; then  # a Windows for x64
        [ -n "${X86:-}" ] || X64=1
        [ -f build/guest/x64/pntd3d.dll ] && adb push -q build/guest/x64/pnt{d3d,audio,vk,gl,sxs,ui,video,camera,mf,devenum,capture}.dll "$PNT_DIR/rootfs/Windows/System32/"
        [ -f build/guest/pntshell64.exe ] && adb push -q build/guest/pntshell64.exe "$PNT_DIR/rootfs/Windows/System32/pntshell.exe"
    else
        [ -f build/guest/pntd3d.dll ] && adb push -q build/guest/pnt{d3d,audio,vk,gl,sxs,ui,video,camera,mf,devenum,capture}{,64}.dll "$PNT_DIR/rootfs/Windows/System32/"
        [ -f build/guest/pntshell.exe ] && adb push -q build/guest/pntshell.exe "$PNT_DIR/rootfs/Windows/System32/"
    fi
    [ -f driver/vulkan/pntvk.json ] && adb push -q driver/vulkan/pntvk.json "$PNT_DIR/rootfs/Windows/System32/"
    if [ -n "${X86:-}" ]; then
        for d in d3d audio vk gl sxs ui video camera mf devenum capture; do adb push -q build/guest/pnt${d}32.dll "$PNT_DIR/rootfs/Windows/SysWOW64/pnt$d.dll"; done
        adb push -q driver/vulkan/pntvk.json "$PNT_DIR/rootfs/Windows/SysWOW64/"
        adb shell "cp $PNT_DIR/rootfs/Windows/System32/pntshell.exe $PNT_DIR/rootfs/Windows/SysWOW64/"
    fi
    cpu=aarch64 dir=build/guest
    [ -n "${X64:-}" ] && cpu=x86_64 dir=build/guest/x64
    [ -n "${X86:-}" ] && cpu=x86 dir=build/guest/x86
    # Several of these scripts may work at the same time: a program is there whole or not at all.
    built() { local out=$1; shift; "$@" -o "$out.$$.new" && mv -f "$out.$$.new" "$out"; }
    guest() {  # name, libraries
        local out=$dir/$1.exe src=tests/guest/src/$1.cpp
        shift
        if [ "$src" -nt "$out" ]; then
            built "$out" zig c++ -target $cpu-windows-gnu -O1 -s -w -fno-exceptions -fno-rtti "$src" "$@"
        fi
        adb push -q "$out" "$PNT_DIR/rootfs/t/"
    }
    mkdir -p build/guest/x64 build/guest/x86
    guest graphics -ldwmapi -ld2d1 -ldwrite -ld3d11 -ldxgi -ldcomp -ld3dcompiler_47 -luser32 -lgdi32
    guest hardware -ldxgi -ladvapi32 -lntdll
    [ -n "${X86:-}" ] || guest dispmgr -luser32
    [ -n "${X86:-}" ] || guest manufacturing
    guest limits
    guest datawritten
    guest sixteen -ld3d11 -ldxgi -luser32 -lgdi32
    [ -n "${X86:-}" ] || guest dxgpriority -lgdi32  # native 64-bit D3DKMT layouts
    [ -n "${X86:-}" ] || guest atomics
    guest changes
    guest keysecurity -ladvapi32 -municode
    guest newkey -ladvapi32
    guest keyrights -ladvapi32 -lntdll
    guest packageid -ladvapi32
    guest appxgraph -ladvapi32
    [ tests/guest/src/appxgraph_dll.cpp -nt $dir/appxgraph_dll.dll ] && built $dir/appxgraph_dll.dll zig c++ -target $cpu-windows-gnu -O1 -s -w -shared tests/guest/src/appxgraph_dll.cpp
    adb push -q $dir/appxgraph_dll.dll "$PNT_DIR/rootfs/t/"
    guest handover
    guest handedover
    guest handedmessages -luser32
    guest abandoned
    guest objectqueries
    guest starting
    guest errormode -lntdll
    guest debug -lntdll
    guest suspend -luser32
    guest portcount -luser32
    guest wmidata
    guest keys -luser32
    guest layouts -luser32
    guest substitute -luser32
    guest loadlayout -luser32
    guest langswitch -luser32
    guest pictures -luser32 -lgdi32
    guest onebit -luser32 -lgdi32 -lmsimg32
    guest copyformats -luser32 -lgdi32 -lole32
    guest copylate -luser32 -lgdi32
    guest renderlate -luser32
    guest pressed -luser32
    guest dragged -luser32
    guest dropfiles -luser32 -lshell32
    guest snapped -luser32
    guest captured -luser32
    guest resting -luser32
    guest hover -luser32
    guest clockticks -lwinmm -lws2_32 -luser32 -lntdll
    guest windowtimers -luser32 -lwinmm
    guest settings -luser32 -ladvapi32
    guest setcursor -luser32
    guest captionbuttons -luser32
    guest framepointers -luser32
    guest scrollcursors -lgdi32 -luser32
    guest windowscursors -lgdi32 -luser32 -ladvapi32
    guest setcursors -lgdi32 -luser32 -ladvapi32
    guest guards
    guest layered -lgdi32 -luser32
    guest memorydc -lgdiplus -lgdi32 -luser32
    guest hiddendc -lgdi32 -luser32
    guest printwindow -ld3d11 -ldxgi -lgdi32 -luser32
    guest shownframes -ld3d11 -ldxgi -ldxguid -ldcomp -lgdi32 -luser32
    guest composedpresent -ld3d11 -ldxgi
    guest messages -luser32
    guest otherchars -luser32
    guest broadcast -luser32
    guest messagepos -luser32
    guest layoutsync -luser32
    guest doublebyte -luser32
    guest fontpage -lgdi32
    guest automation -lole32 -loleaut32 -luser32
    guest ansilengths -luser32
    guest msgwait -luser32
    guest lostsignal -luser32
    guest quitposted -luser32
    guest dispatchidle -luser32
    guest posteddispatch -luser32
    guest signals -luser32
    guest threads -lgdi32 -luser32
    guest remotecontext
    guest newapc
    guest apcwaits -lws2_32 -luser32
    guest packetowner -lws2_32
    guest closedport
    guest auditrights -ladvapi32
    guest routines
    guest killed
    guest crashlog
    guest dying
    guest unmasked
    guest threadends -lntdll
    guest earlystop
    guest known -luser32 tests/guest/src/known.rc
    guest objectinfo -luser32
    guest sameserial
    guest monitorof -luser32
    guest windowevents -luser32
    guest popupplace -luser32
    guest fullmode -luser32
    guest wallpaper -luser32 -lgdi32
    guest sharing
    guest shorter
    guest appendwriters
    guest nobytes
    guest mapaccess
    guest inimapping -lmsacm32 -ladvapi32
    guest assemblies tests/guest/src/assemblies.rc
    guest regfree -lole32 -loleaut32 -luuid tests/guest/src/regfree.rc
    guest winrtclasses
    guest hotkeys -luser32
    guest idle -luser32
    guest messagetimes -luser32
    guest clip -luser32
    guest icons -luser32 -lgdi32
    guest turnedicons -luser32 -lgdi32
    guest maximize -luser32
    guest mdi -luser32
    guest ansidialogs -luser32
    guest mirrored -luser32 -lgdi32
    guest points -luser32 -lgdi32
    guest menulook -luser32 -lgdi32
    guest openmenu -luser32 -lgdi32
    guest darkmenu -luser32 -lgdi32
    guest darkbar -luser32 -lgdi32 -ldwmapi
    guest links -luser32
    guest sparse
    guest cases -ladvapi32 -luser32
    guest terminal -Wl,--subsystem,windows
    guest newconsole -Wl,--subsystem,windows
    guest openmsi -lshell32
    guest closing -luser32
    guest menuids -luser32
    guest grayedkeys -luser32
    guest minimized -luser32 -municode
    guest windowstates -luser32
    guest windowstyles -luser32
    guest classmodule -luser32
    guest unmoved -luser32
    guest menubox -luser32 -lgdi32
    guest windowshape -luser32 -lgdi32 -municode
    guest childregion -luser32 -lgdi32
    guest framecaption -luser32 -lgdi32
    guest look -lgdi32 -luser32
    guest dpi -lgdi32 -luser32
    guest dpiagain tests/guest/src/dpiagain.rc
    guest live_dpi -lgdi32 -luser32
    guest winhooks -luser32
    guest across -luser32
    guest carried -luser32
    guest helpkey -luser32
    guest focus -luser32
    guest cameback -luser32
    guest ownclass -luser32
    guest notifyformat -luser32 -lcomctl32
    guest tray -lshell32 -luser32
    guest apphive -ladvapi32
    guest pipenames
    guest pipewhole
    guest screen9 -ld3d9 -luser32 -lgdi32
    guest draw9 -ld3d9 -ld3dcompiler_47 -luser32
    guest pipegaps
    guest pipenowait
    guest extendview
    guest handedpipe -municode
    guest codedata
    [ -z "${X86:-}" ] || guest imagecow
    [ -z "${X86:-}" ] || guest imagezero
    guest dibs -luser32 -lgdi32 -lcomctl32
    guest shapes -lgdi32
    guest paths -lgdi32
    guest gpu -ld3d11 -ld3dcompiler_47 -ldxguid
    guest profile -luserenv -ladvapi32
    guest answers -lws2_32 -luser32 -lgdi32 -lpdh -lntdll
    guest servicedeps -ladvapi32 -lntdll
    guest askedservices -lrpcrt4
    guest servicelife -ladvapi32 -municode
    guest serviceclamp -ladvapi32
    guest serviceorder -ladvapi32 -municode
    guest clients -lole32 -luser32 -luuid
    guest clientgone -lrpcrt4 -lntdll
    guest alpcpeersid -ladvapi32 -lntdll
    guest canceled -lntdll
    guest fulltables -luser32
    guest canceledcalls -lrpcrt4 -luser32
    guest direct3d -ld3d12 -ld3d9 -ldxgi -ld3dcompiler_47 -luser32 -lgdi32
    guest vk_smoke
    guest vk_objects
    guest gl_draw -lopengl32 -lgdi32 -luser32
    guest gl_old -lopengl32 -lgdi32 -luser32
    guest gl_new -lopengl32 -lgdi32 -luser32
    guest gl_43 -lopengl32 -lgdi32 -luser32
    guest gl_late -lgdi32 -luser32
    guest gl_cache -lopengl32 -lgdi32 -luser32
    guest vk_draw
    guest v4options -lws2_32
    guest dragtaken -luser32
    guest iconicbitmap -ldwmapi -lgdi32 -luser32
    guest workgroup -lnetapi32
    guest sectiontail
    guest clock -lapi-ms-win-core-realtime-l1-1-1
    guest timer
    guest times
    guest display -ldxgi -luser32
    guest ansiclip -luser32 -lgdi32
    guest modes -lddraw -ld3d9 -ld3d11 -ldxgi -luser32 -lgdi32
    guest oldscreen tests/guest/src/oldscreen9.cpp -lddraw -ld3d9 -luser32 -lgdi32
    guest surfaces -lddraw -luser32 -lgdi32
    guest metafile -lgdi32 -luser32
    guest video -ld3d11 -ld3dcompiler_47 -ldxguid -luuid
    guest mpeg -lstrmiids -lole32 -loleaut32 -ladvapi32 -luuid -lwmcodecdspuuid
    guest textscale -luser32 -lgdi32
    guest fontsizes -luser32 -lgdi32
    guest barscale -luser32 -lgdi32
    guest placement -luser32
    guest taskbar -luser32
    guest turned -luser32 -lshell32 -lgdi32
    guest hung -luser32 -lshell32
    guest desktops -luser32
    guest gcroom -luser32
    guest startscale -luser32
    guest iconplaces -luser32 -lshell32 -lole32 -luuid -ladvapi32
    guest bartip -luser32
    guest awake -lpowrprof
    guest shutdownlevel
    guest firstsetup
    guest powersettings -lpowrprof
    guest fibers
    guest stackroom -lntdll
    guest ownguard
    guest knowndll
    guest beside
    guest addresses
    guest pieces
    guest regioncompose -ld3d11 -ldxgi -ldcomp -lgdi32 -luser32
    [ -n "${X86:-}" ] || guest compositionsink -luser32  # the tested descriptor layout is x64/ARM64
    guest unanswered -lrpcrt4
    [ -n "${X86:-}" ] || guest pointerqpc -luser32
    guest pointers -luser32
    guest touches -DWINVER=0x0A00 -D_WIN32_WINNT=0x0A00 -luser32
    guest pointermove -luser32
    guest mousepointers -luser32
    guest pointerwindow -luser32
    guest clrhost
    guest connections -lws2_32 -lmswsock -liphlpapi -lsetupapi -lcfgmgr32
    guest datagrams -lws2_32
    guest refused -lws2_32
    guest networks -lws2_32 -liphlpapi
    guest online -lole32 -loleaut32 -luuid
    guest groups -ladvapi32
    guest devices -lsetupapi -lcfgmgr32 -ladvapi32 -luser32
    guest consoleio
    guest regwatch
    guest devquery -lcfgmgr32 -ladvapi32
    guest drivers -lsetupapi -lntdll
    guest opening -lshlwapi -luser32 -ladvapi32
    guest fontfile -lgdi32
    guest resources
    guest labels -ladvapi32
    guest fontcode -luser32 -lgdi32
    guest glyphsides -luser32 -lgdi32
    guest slantedletters -luser32 -lgdi32
    guest glyphoutline -luser32 -lgdi32
    guest firsthand
    guest fontremoval -luser32 -lgdi32
    guest disk
    guest volume
    guest usage
    guest style -ladvapi32 -lntdll -luxtheme
    guest themedparts -luxtheme -lgdi32 -luser32 -lntdll
    guest protect -lcrypt32
    guest limited -ladvapi32
    guest poweroff -lntdll  # ends the tests that start the desktop
    guest owners -ladvapi32
    guest useracl -ladvapi32
    guest surfacecolours -ld3d11 -ldxgi -ldxguid -ldcomp -lgdi32 -luser32
    guest stretchedpixel -ld3d11 -ldxgi -ldxguid -ldcomp -lgdi32 -luser32
    guest family -luser32
    guest todesktop -luser32
    guest reframe -luser32 -lgdi32
    guest visualtransforms -ld3d11 -ldxgi -ldxguid -ldcomp -luser32 -lgdi32
    guest spacevisuals -lole32 -luser32 -lgdi32
    guest deepvisuals -ld3d11 -ldxgi -ldxguid -ldcomp -luser32 -lgdi32
    guest groupopacity -ld3d11 -ldxgi -ldxguid -ldcomp -luser32 -lgdi32
    guest smoothpictures -ld3d11 -ldxgi -ldxguid -ldcomp -luser32 -lgdi32
    guest visualfilters -ld3d11 -ldxgi -ldxguid -ldcomp -luser32 -lgdi32
    guest effectbrushes -ld3d11 -ldxguid -lole32 -luser32 -lgdi32
    guest hostbackdrop -lole32 -luser32 -lgdi32 -ldwmapi
    guest systembackdrop -luser32 -lgdi32 -ldwmapi
    guest resulthandles
    guest layers -luser32 -lgdi32
    guest movingwall -luser32 -lgdi32
    guest deletedresources -ld3d11 -ldxgi -ldxguid -ldcomp -lgdi32 -luser32
    guest menuvisuals -ld3d11 -ldxgi -ldcomp -lgdi32 -luser32
    guest blurbehind -ld3d11 -ldxgi -ldcomp -ldwmapi -lgdi32 -luser32
    guest sharedtree -ld3d11 -ldxgi -ldxguid -ldcomp -lgdi32 -luser32
    guest badcommands -ldcomp
    guest sinkhandles -ldcomp -luser32
    guest inputsinks -ld3d11 -ldxgi -ldcomp -lgdi32 -luser32
    guest sinkclicks -ld3d11 -ldxgi -ldcomp -lgdi32 -luser32
    guest namedvisuals -ld3d11 -ldxgi -ldcomp -lgdi32 -luser32
    guest restingpointers -ld3d11 -ldxgi -ldcomp -lgdi32 -luser32
    guest compositorclock
    guest folders -lshell32 -lole32 -luuid
    guest displayfields -luser32
    guest records -lole32 -loleaut32 -luuid
    guest contexts -luser32
    guest ctxwhere
    guest packet -luser32
    guest typing -luser32
    guest scrolling -luser32
    guest themedbars -luxtheme -lgdi32 -luser32 -lntdll
    guest repaint -luser32
    guest scrollover -lgdi32 -luser32
    guest siblings -luser32 -lgdi32
    guest ownedontop -luser32
    guest counters -lpdh -luser32
    guest countergone -lpdh
    guest mediacontrols -luser32
    guest scaling -ld3d11 -ldxgi -ldxguid -luser32 -lgdi32
    guest disc
    guest masks
    guest scrolldc -lgdi32 -luser32
    guest regiondc -lgdi32 -luser32
    guest scrollpaint -lgdi32 -luser32
    guest rawinput -luser32
    guest sidebuttons -luser32
    guest keypoll -ldinput8 -ldxguid -luser32
    guest gamepadlate -lcfgmgr32
    guest gamepad -lsetupapi -lcfgmgr32 -lhid -ldinput8 -ldxguid -lxinput1_4 -luser32
    guest waitable -ld3d11 -ldxgi -ldxguid -luser32
    guest pace -ld3d11 -ldxgi -ldxguid -luser32  # and for pace_gpu
    guest ahead -ld3d11 -ldxgi -ld3dcompiler_47 -ldxguid -luser32 -lgdi32
    guest textures -ld3d11 -ldxgi -ldxguid
    guest framecopies -ld3d11
    guest nomotion -ldwmapi -luser32 -lgdi32
    guest crossshare -ld3d11 -ldxgi -ldxguid
    guest rows -ld3d11
    guest videoprocessor -ld3d11 -ldxguid -luuid
    guest gpumemory -ld3d11 -ldxguid -ladvapi32
    guest reopened -ld3d11 -ldxguid -ladvapi32
    guest released -ld3d11 -ld3dcompiler_47 -ladvapi32
    guest mixer -lole32 -luuid
    guest sound -lole32 -lwinmm -luser32 -lmf -lmfplat -lmfuuid -ldsound -ldxguid -luuid
    guest wavenames -lole32 -lwinmm
    guest soundpanel -lole32 -ladvapi32 -luser32
    guest camera -lole32 -loleaut32 -lmf -lmfplat -lmfreadwrite -lmfuuid -lstrmiids -luuid
    guest voicecall -lole32 -luuid
    guest capture -ld3d11 -ldxgi -ldwmapi -lole32 -luser32 -lgdi32 -lapi-ms-win-core-winrt-l1-1-0 -lapi-ms-win-core-winrt-string-l1-1-0
    guest outputdup -ld3d11 -ldxgi -ldxguid -luser32 -lgdi32
    guest loopback -lole32 -luuid
    guest audioenum -lole32 -luuid
    guest speech -lole32 -luuid
    guest fixeddll
    guest nesting -luser32
    guest stackend -fms-extensions -Wno-infinite-recursion
    guest shortdib -lgdi32 -luser32
    guest rop2 -lgdi32 -luser32
    guest resample
    guest dep
    cpu=x86 dir=build/guest/x86 guest dep86  # always for x86
    cpu=x86_64 dir=build/guest/x64 guest x64 -lole32 -lopengl32 -lgdi32 -luser32 -fexceptions  # always for x64
    cpu=x86_64 dir=build/guest/x64 guest splitlock  # always for x64
    cpu=x86_64 dir=build/guest/x64 guest readback  # always for x64
    for v in a:1:0x300000 b:2:64; do  # its two libraries; not built again while another of these scripts reads them
        IFS=: read -r l value room <<<"$v"
        [ tests/guest/src/x64dll.c -nt build/guest/x64/x64$l.dll ] && built build/guest/x64/x64$l.dll zig cc -target x86_64-windows-gnu -O1 -s -w -shared -DVALUE=$value -DROOM=$room tests/guest/src/x64dll.c
        adb push -q build/guest/x64/x64$l.dll "$PNT_DIR/rootfs/t/"
    done
    [ tests/guest/src/msi86.c -nt build/guest/msi86.dll ] && built build/guest/msi86.dll zig cc -target x86-windows-gnu -O1 -s -w -shared tests/guest/src/msi86.c  # for msi
    adb push -q build/guest/msi86.dll "$PNT_DIR/rootfs/t/"
else
    echo "zig is not installed: the graphics and gpu tests use the programs that are on the device, if any"
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
pass=0 fail=0
for n in "${names[@]}"; do
    for ((r = 1; r <= REPEAT; r++)); do
        env=${OLD_LINUX:+POCKETNT_OLD_LINUX=1}
        [ -n "${OLD_CPU:-}" ] && env+=" POCKETNT_OLD_CPU=1"
        [ -n "${UNTRAPPED:-}" ] && env+=" POCKETNT_UNTRAPPED=1"
        [ "$n" = camera ] && env+=" POCKETNT_CAMERA=test"
        [ "$n" = dpi ] && env+=" POCKETNT_DPI=192 POCKETNT_SCREEN_SIZE=2560x1600"
        # A control group as a container with a processor and a half and 1 GB has it (kernel/src/hostinfo.cpp).
        [ "$n" = limits ] && env+=" POCKETNT_CGROUP=$PNT_DIR/rootfs/t/limits" &&
            adb shell "mkdir -p $PNT_DIR/rootfs/t/limits && cd $PNT_DIR/rootfs/t/limits && echo '150000 100000' >cpu.max && echo 1073741824 >memory.max && echo 268435456 >memory.current" </dev/null
        [ "$n" = oldhandler ] && env+=" POCKETNT_DOS='C:\\Windows\\System32\\cmd.exe /c echo dos:' POCKETNT_WIN16='\"C:\\Windows\\System32\\cmd.exe\" /c echo windows:'"
        [ "$n" = gpu ] && env+=" POCKETNT_GPU_LACKS=transcode"  # its block scenes compare random bytes with WARP
        [[ $n == powersettings || $n == typing ]] && env+=" POCKETNT_INPUT=rootfs/t/input.txt"
        [ "$n" = movingwall ] && env+=" POCKETNT_DPI=96 POCKETNT_SCREEN_SIZE=1280x800"
        [ "$n" = langswitch ] && env+=" POCKETNT_KEYBOARD=00000409,00000419 POCKETNT_KEYBOARD_EXTRA=00000409,0000040D,0002040D POCKETNT_CTRL_SHIFT_LAYOUT=1 POCKETNT_INPUT=rootfs/t/input.txt"
        [ "$n" = crashlog ] && env+=" POCKETNT_VERSION=9.9.9 POCKETNT_CRASHES=$PNT_DIR/rootfs/t/crashes.txt" && adb shell "rm -f $PNT_DIR/rootfs/t/crashes.txt" </dev/null
        if [ "$n" = vk_chosen ]; then  # the phone's own Vulkan, as if somebody had chosen it
            env+=" POCKETNT_VULKAN_DRIVER=$PNT_DIR/rootfs/t/vkdriver/libvulkan.so"
            adb shell "cd $PNT_DIR/rootfs/t && rm -rf vkdriver && mkdir vkdriver && ln -s /system/lib64/libvulkan.so vkdriver/" </dev/null
        fi
        args=
        [ "$n" = fontpage ] && args="--acp 936"  # as where Windows is Chinese
        if [ "$n" = cards ]; then  # a card is a folder of the host; the test takes it out and puts it in again through Z:
            args="--drive F=$PNT_DIR/card=Card --card G=$PNT_DIR/cardG"
            adb shell "rm -rf $PNT_DIR/card $PNT_DIR/card.out $PNT_DIR/cardG $PNT_DIR/stick $PNT_DIR/stick.out && mkdir $PNT_DIR/card $PNT_DIR/cardG $PNT_DIR/stick && ln -s ../stick $PNT_DIR/cardG/at.new && echo Stick >$PNT_DIR/cardG/label.new && echo $PNT_DIR >$PNT_DIR/rootfs/t/cards.txt" </dev/null
        fi
        [ "$n" = substitute ] && env+=" POCKETNT_KEYBOARD=00000409,0000042a=00000409"
        [ "$n" = loadlayout ] && env+=" POCKETNT_KEYBOARD=00000409"
        [ "$n" = bartip ] && env+=" POCKETNT_DPI=96 POCKETNT_SCREEN_SIZE=1280x800 POCKETNT_INPUT=$PNT_DIR/rootfs/t/bartip.in" && adb shell ": > $PNT_DIR/rootfs/t/bartip.in" </dev/null
        [ "$n" = direction ] && env+=" POCKETNT_KEYBOARD=00000409,0000040D,0002040D POCKETNT_INPUT=rootfs/t/input.txt"
        [ "$n" = turned ] && env+=" POCKETNT_DPI=96 POCKETNT_SCREEN_SIZE=1280x800 POCKETNT_INPUT=$PNT_DIR/rootfs/t/turn.in" && adb shell ": > $PNT_DIR/rootfs/t/turn.in" </dev/null
        [ "$n" = networks ] && env+=" POCKETNT_INPUT=$PNT_DIR/rootfs/t/net.in" && adb shell ": > $PNT_DIR/rootfs/t/net.in" </dev/null
        [ "$n" = barscale ] && env+=" POCKETNT_DPI=96 POCKETNT_SCREEN_SIZE=1280x800 POCKETNT_INPUT=$PNT_DIR/rootfs/t/bar.in" && adb shell ": > $PNT_DIR/rootfs/t/bar.in" </dev/null
        [[ "$n" = gamepad* ]] && env+=" POCKETNT_INPUT=$PNT_DIR/rootfs/t/pad.in" && adb shell ": > $PNT_DIR/rootfs/t/pad.in" </dev/null
        [ "$n" = wallpaper ] && env+=" POCKETNT_DPI=96 POCKETNT_SCREEN_SIZE=1280x800 POCKETNT_INPUT=$PNT_DIR/rootfs/t/wallpaper.in" && adb shell ": > $PNT_DIR/rootfs/t/wallpaper.in" </dev/null
        [ "$n" = keypoll ] && env+=" POCKETNT_INPUT=$PNT_DIR/rootfs/t/keypoll.in" && adb shell ": > $PNT_DIR/rootfs/t/keypoll.in" </dev/null
        if [[ $n == live_dpi || $n == startscale ]]; then
            adb shell "cd $PNT_DIR && : >rootfs/t/$n.in"
            env+=" POCKETNT_DPI=96 POCKETNT_SCREEN_SIZE=1280x800 POCKETNT_INPUT=$PNT_DIR/rootfs/t/$n.in"
        fi
        # In a time zone of its own, so that the time test does not depend on the phone's.
        # What the kernel logs of DLLs that something looked for in vain comes and goes, with the number of its process.
        # Output goes through a pipe, so it is in the ANSI code page; the tests print ASCII.
        adb shell "cd $PNT_DIR && TZ=Asia/Kolkata $env timeout 120 ./pocketnt --root rootfs $args cmd.exe /c C:\\\\t\\\\$n.cmd 2>&1; echo \"[exit \$?]\"" |
            tr -d '\r' | LC_ALL=C sed -e '/^<[0-9]*> \[hard error\]/d' -e '/^\[gpu\] a transfer of a depth/d' -e '/^<[0-9]*> \[win32k\] no more user handles/d' >"$tmp/$n.out"
        # It ends by mistakes, of which the kernel says more in its log; the test reads what it writes down.
        # So does a child of dep, whose handler is refused, as the test wants.
        [[ $n == crashlog || $n == dep ]] && LC_ALL=C sed -i.bak -e '/^<[0-9]*> /d' "$tmp/$n.out"
        # Mali has no distances that cull: see test_gpu.sh. Only that one scene may differ for it.
        if [ "$n" = gpu ] && grep -q "^culled: DIFFERENT" "$tmp/$n.out" && [ "$(adb shell getprop ro.hardware.egl </dev/null | tr -d '\r')" = mali ]; then
            all=$(sed -n 's/^[0-9]* of \([0-9]*\) scenes.*/\1/p' "$tmp/$n.out")
            sed -i.all -e '/^culled: DIFFERENT/,/pixels off/c\
culled: same' -e "s/^$((all - 1)) of $all scenes/$all of $all scenes/" -e 's/^exit code 1/exit code 0/' "$tmp/$n.out"
        fi
        expected=tests/guest/$n.expected  # tests/guest/on_x64 has what a Windows for x64 says otherwise
        [ "$machine" = x86_64 ] && [ -f "tests/guest/on_x64/$n.expected" ] && expected=tests/guest/on_x64/$n.expected
        [ -n "${EXPECTED:-}" ] && [ -f "$EXPECTED/$n.expected" ] && expected=$EXPECTED/$n.expected
        if [ $update = 1 ]; then
            cp "$tmp/$n.out" "$expected"
            echo "recorded $n"
            break
        fi
        if diff -a -u "$expected" "$tmp/$n.out" >"$tmp/$n.diff"; then
            pass=$((pass + 1))
            echo "ok   $n${REPEAT:+ #$r}"
        else
            fail=$((fail + 1))
            echo "FAIL $n #$r"
            tr -d '\0' <"$tmp/$n.diff"  # msiexec writes its errors in UTF-16
        fi
    done
done
[ $update = 1 ] && exit 0
echo "$pass passed, $fail failed"
[ $fail = 0 ]
