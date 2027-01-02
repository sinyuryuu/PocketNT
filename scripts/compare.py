#!/usr/bin/env python3
"""Compares the build at hand with a released one: the same programs are kept open with each for some minutes, on a connected phone.

  ANDROID_SERIAL=... PNT_DIR=... scripts/compare.py OLD.apk [--minutes 3] [--only name,name]

It says of each program whether its window is there at the end, what ended by itself, and how much of the processor and memory it used.
A program that worked with the old one and not with the new one makes the exit code 1. Programs that are not in PNT_DIR's Windows are left out.
Each version gets its own kernel and drivers; Windows and the programs are the same ones. The drivers of the build are put back at the end.
"""
import argparse
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import time
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
DIR = os.environ.get("PNT_DIR", "/data/local/tmp/pnt")
# name: path and arguments, and what one of its windows is called or is of
PROGRAMS = {
    "explorer": (r"C:\Windows\explorer.exe", r"C:\Windows", r"CabinetWClass '"),
    "notepad": (r"C:\Windows\System32\notepad.exe", "", r"Notepad '"),
    "taskmgr": (r"C:\Windows\System32\Taskmgr.exe", "-d", r"TaskManagerWindow '"),
    "regedit": (r"C:\Windows\regedit.exe", "", r"RegEdit_RegEdit '"),
    "powershell": (r"C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe", "-NoExit -Command $host.UI.RawUI.WindowTitle='compared'", r"'compared"),
    "edge": (r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe", "--no-first-run https://example.com/", r"Chrome_WidgetWin_1 '.*Edge'"),
    "chrome": (r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe", "--no-first-run https://example.com/", r"Chrome_WidgetWin_1 '.*Chrome'"),
    "firefox": (r"C:\Program Files\Mozilla Firefox\firefox.exe", "https://example.com/", r"MozillaWindowClass '.*Firefox"),
    "7zip": (r"C:\Program Files\7-Zip\7zFM.exe", "", r"7-Zip::FM '"),
    "putty": (r"C:\Program Files\PuTTY\putty.exe", "", r"PuTTYConfigBox '"),
    "sumatrapdf": (r"C:\Program Files\SumatraPDF\SumatraPDF.exe", "", r"SUMATRA_PDF_FRAME '"),
    "vlc": (r"C:\Program Files\VideoLAN\VLC\vlc.exe", "--no-qt-privacy-ask", r"'VLC media player'"),
    "winmerge": (r"C:\Program Files\WinMerge\WinMergeU.exe", "", r"WinMergeWindowClassW '"),
    "paint.net": (r"C:\Program Files\paint.net\paintdotnet.exe", "", r"'Untitled - Paint.NET"),
    "pwsh": (r"C:\Program Files\PowerShell\7\pwsh.exe", "-NoExit -Command $host.UI.RawUI.WindowTitle='seven'", r"'seven"),
    "potplayer": (r"C:\Program Files\DAUM\PotPlayer\PotPlayerMini64.exe", "", r"PotPlayer64 '"),
    "metatrader": (r"C:\t\mt5setup.exe", "", r"'MetaTrader 5"),
    "arke": (r"C:\t\arke.exe", "", r"'.*Arke'"),
    "x86-7zip": (r"C:\Program Files (x86)\7-Zip\7zFM.exe", "", r"7-Zip::FM '"),
    "x86-notepad++": (r"C:\Program Files (x86)\Notepad++\notepad++.exe", "", r"Notepad\+\+ '"),
    "x86-vlc": (r"C:\Program Files (x86)\VideoLAN\VLC\vlc.exe", "--no-qt-privacy-ask", r"'VLC media player'"),
    "x86-dev-cpp": (r"C:\Program Files (x86)\Dev-Cpp\devcpp.exe", "", r"TMainForm '|'Dev-C\+\+"),
    "x86-mpc-hc": (r"C:\x86\mpc\mpc-hc.exe", "", r"MediaPlayerClassicW '"),
}
AT_ONCE = 5
DRIVERS = [f"pnt{d}" for d in ("d3d", "audio", "vk", "gl", "sxs", "ui", "video")]


def adb(*args, **more):
    return subprocess.run(["adb", *args], stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace", **more).stdout


def sh(command):
    return adb("shell", f"cd {DIR}; {command}")


def put(name, files):
    """Pushes a version: the kernel as cmp-NAME, its helpers and drivers over those that are there."""
    for local, there in files:
        adb("push", "-q", str(local), f"{DIR}/{there}")
    sh("chmod 755 cmp-* pntgpu pntvk pntsound pntvideo")


def from_apk(apk, to):
    with zipfile.ZipFile(apk) as z:
        z.extractall(to, [n for n in z.namelist() if n.startswith(("assets/pnt", "lib/"))])
    return files_of(pathlib.Path(to) / "assets", lambda n: pathlib.Path(to) / f"lib/arm64-v8a/lib{n}.so", "cmp-old")


def files_of(drivers, helper, kernel):
    files = [(helper("pocketnt"), kernel)] + [(helper(n), n) for n in ("pntgpu", "pntvk", "pntsound", "pntvideo")]
    for d in DRIVERS:
        for suffix, folder, there in (("", "System32", d), ("64", "System32", d + "64"), ("32", "SysWOW64", d)):
            if (drivers / f"{d}{suffix}.dll").exists():
                files.append((drivers / f"{d}{suffix}.dll", f"rootfs/Windows/{folder}/{there}.dll"))
    files.append((drivers / "pntshell.exe", "rootfs/Windows/System32/pntshell.exe"))
    return files


def usage():
    """Of each running program of Windows: processor seconds and megabytes. Which process runs what is in the kernel's log only."""
    exes = {m[2]: m[1].lower() for m in re.finditer(r"started [^\n]*?([^\\/\n]+\.exe) as child (\d+):", sh("grep -a ' as child ' cmp.log"), re.I)}
    out = {}
    for line in sh("ps -A -o PID,RSS,TIME+").splitlines():
        m = re.match(r"\s*(\d+)\s+(\d+)\s+([\d:.]+)", line)
        if not m or m[1] not in exes:
            continue
        seconds = 0.0
        for part in m[3].split(":"):
            seconds = seconds * 60 + float(part)
        cpu, mb = out.get(exes[m[1]], (0, 0))
        out[exes[m[1]]] = cpu + seconds, mb + int(m[2]) / 1024
    return out


def run(kernel, names, minutes):
    """Keeps these programs open and says of each: is its window there, processor seconds, megabytes, and what was written down of its end."""
    start = "@echo off\r\n" + "".join(f'start "" "{PROGRAMS[n][0]}" {PROGRAMS[n][1]}\r\nping -n 3 127.0.0.1 >nul\r\n' for n in names)
    start += f"ping -n {int(minutes * 60) + 60} 127.0.0.1 >nul\r\n"
    with tempfile.NamedTemporaryFile("w", suffix=".cmd", newline="", delete=False) as f:
        f.write(start)
    adb("push", "-q", f.name, f"{DIR}/rootfs/t/compare.cmd")
    os.unlink(f.name)
    sh("rm -f cmp.log cmp.in cmp.end; touch cmp.in")
    # By a program with windows, as from the desktop: what a program in a terminal starts has no console of its own, and PowerShell ends.
    session = subprocess.Popen(["adb", "shell", f"cd {DIR}; POCKETNT_CRASHES={DIR}/cmp.end POCKETNT_INPUT=cmp.in timeout {int(minutes * 60) + 90} ./{kernel} --root rootfs "
                                f"--log {DIR}/cmp.log -v rundll32.exe shell32.dll,ShellExec_RunDLL 'C:\\t\\compare.cmd' >/dev/null 2>&1"], stdin=subprocess.DEVNULL)
    time.sleep(minutes * 60 + 3 * len(names))
    used = usage()
    sh("echo 'd 0' >> cmp.in")
    time.sleep(6)
    log = sh("grep -a '\\[tree\\]' cmp.log")
    ends = sh("cat cmp.end 2>/dev/null; grep -a '\\[crash\\]' cmp.log")
    sh(f"pkill -9 -f '[l]og {DIR}/cmp.log'")
    session.wait()
    found = {}
    for n in names:
        exe = PROGRAMS[n][0].rsplit("\\", 1)[1]
        end = [x for x in ends.splitlines() if exe.lower() + " (" in x.lower()]
        found[n] = bool(re.search(PROGRAMS[n][2], log)), *used.get(exe.lower(), (0.0, 0.0)), re.sub(r"^.*?(\S+\.exe \()", r"\1", end[0])[:110] if end else ""
    return found


def main():
    p = argparse.ArgumentParser()
    p.add_argument("old")
    p.add_argument("--minutes", type=float, default=3)
    p.add_argument("--only", default="")
    a = p.parse_args()
    there = [n for n, (path, _, _) in PROGRAMS.items() if "there" in sh(f"[ -f 'rootfs/{path[3:]}' ] && echo there".replace("\\", "/"))]
    print(f"not there: {', '.join(n for n in PROGRAMS if n not in there) or 'none'}", flush=True)
    if a.only:
        there = [n for n in there if n in a.only.split(",")]
    # Two with the same exe would be counted together: not in one group.
    groups = []
    for n in there:
        exe = PROGRAMS[n][0].rsplit("\\", 1)[1]
        for g in groups:
            if len(g) < AT_ONCE and all(PROGRAMS[o][0].rsplit("\\", 1)[1] != exe for o in g):
                g.append(n)
                break
        else:
            groups.append([n])
    results = {}
    with tempfile.TemporaryDirectory() as tmp:
        new = files_of(ROOT / "build/guest", lambda n: ROOT / "build/android" / n, "cmp-new")
        for version, files in (("old", from_apk(a.old, tmp)), ("new", new)):
            put(version, files)
            results[version] = {}
            for g in groups:
                results[version].update(run(f"cmp-{version}", g, a.minutes))
                print(f"{version}: {', '.join(g)} done", flush=True)
    worse = 0
    print(f"{'':16}{'old':>26}{'new':>26}")
    for n in there:
        o, w = results["old"][n], results["new"][n]
        cell = [f"{'there' if r[0] else 'GONE '} {r[1]:6.0f} s {r[2]:6.0f} MB" for r in (o, w)]
        lost = bool(o[0] and not w[0] or w[3] and not o[3])
        worse += lost
        more = not lost and o[0] and (w[1] > o[1] * 1.3 + 5 or w[2] > o[2] * 1.3 + 50)
        print(f"{n:16}{cell[0]:>26}{cell[1]:>26}{'   WORSE' if lost else '   more than before' if more else '   repaired' if w[0] and not o[0] else ''}")
        for name, r in (("old", o), ("new", w)):
            if r[3]:
                print(f"    {name}: {r[3]}")
    print(f"{worse} worse")
    return worse != 0


sys.exit(main())
