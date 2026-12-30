#!/usr/bin/env python3
"""Asks Microsoft's server whether it still has the Windows images the app downloads, in the size the app expects.

They are read from WindowsImage.java, so there is one list only. Nothing is downloaded.

With --x86 it also checks the numbers that the app knows the 32-bit part of an image by. They change with what setup/main.cpp takes for
that part, and with an old number nobody can add it to a Windows that was installed without it. This needs a C++ compiler, and loads the
directories of these images, about 60 MB each.
"""
import pathlib
import re
import struct
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request

SOURCE = pathlib.Path(__file__).resolve().parent.parent / "app/src/com/pocketnt/app/WindowsImage.java"


def images():
    text = SOURCE.read_text(encoding="utf-8")
    server = re.search(r'SERVER = "([^"]+)"', text)[1]
    builds = dict(re.findall(r'(BUILD_\w+) = "([^"]+)"', text))
    found = re.findall(r'new WindowsImage\(\w+, (BUILD_\w+), "([\w-]+)", "[^"]+", "[^"]+",\s*"([^"]+)",\s*"([^"]+)",\s*(\d+)L,\s*"\w+",\s*(?:"(\w+)"|null)\)', text)
    if not found or len(found) != text.count("new WindowsImage("):
        sys.exit(f"{SOURCE.name} is not as this script expects it")
    return [(f"{build[6:]} {language}", f"{server}{ident}/{builds[build]}{culture}.esd", int(size), x86)
            for build, language, ident, culture, size, x86 in found]


def wrong(url, size):
    """What is wrong with it, None if nothing is."""
    request = urllib.request.Request(url, method="HEAD", headers={"User-Agent": "Android"})
    for _ in range(3):
        try:
            with urllib.request.urlopen(request, timeout=30) as answer:
                got = int(answer.headers.get("Content-Length", 0))
                return None if got == size else f"{got} bytes instead of {size}"
        except urllib.error.HTTPError as e:
            return f"status {e.code}"
        except OSError as e:
            problem = str(e)
    return problem


def directory(url, size, path):
    """Writes the image without the contents of its files: the rest of it is a hole."""
    with open(path, "w+b") as f:
        f.truncate(size)

        def get(at, n):
            asked = urllib.request.Request(url, headers={"User-Agent": "Android", "Range": f"bytes={at}-{at + n - 1}"})
            with urllib.request.urlopen(asked, timeout=60) as answer:
                b = answer.read()
            if len(b) != n:
                raise OSError(f"{len(b)} bytes instead of {n} at {at}")
            f.seek(at)
            f.write(b)
            return b

        def resource(b):  # packed size, flags, where, size
            return int.from_bytes(b[:7], "little"), b[7], *struct.unpack("<QQ", b[8:24])

        header = get(0, 208)
        table = b""
        for at in (48, 72):  # the table of all contents, and the text about the editions
            n, _, where, _ = resource(header[at:at + 24])
            part = get(where, n)
            table = table or part
        for k in range(0, len(table), 50):
            n, flags, where, whole = resource(table[k:k + 24])
            if flags & 2:  # the directory of an edition
                get(where, n)
            elif flags & 16 and whole == 1 << 32:  # many files packed together: only the sizes of its chunks
                unpacked, chunk = struct.unpack("<QI", get(where, 16)[:12])
                get(where + 16, min(n - 16, 4 * ((unpacked + chunk - 1) // chunk)))


def part_for_x86(setup, image, folder):
    """The number that pntsetup has for the 32-bit part. It says it before it unpacks anything."""
    editions = subprocess.run([setup, "list", image], capture_output=True, text=True, check=True).stdout
    index = next(v[0] for v in (line.split("\t") for line in editions.splitlines()) if "Professional" in v)
    p = subprocess.Popen([setup, "add", image, index, folder / "out", "x86", ""], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    said = p.stdout.readline().strip()
    p.kill()
    p.wait()
    return said.removeprefix("contents ")


bad = 0
if "--x86" in sys.argv[1:]:
    with tempfile.TemporaryDirectory() as t:
        folder = pathlib.Path(t)
        setup = folder / "pntsetup"
        sources = sorted((SOURCE.parents[5] / "setup").glob("*.cpp"))
        subprocess.run(["c++", "-std=c++20", "-O2", "-w", "-pthread", "-o", setup, *sources], check=True)
        for language, url, size, x86 in images():
            if not x86:
                continue
            directory(url, size, folder / "image.esd")
            has = part_for_x86(setup, folder / "image.esd", folder)
            print(f"{language}, 32-bit part: {'ok' if has == x86 else f'{has} instead of {x86}'}")
            bad += has != x86
for language, url, size, _ in images():
    problem = wrong(url, size)
    print(f"{language}: {problem or 'ok'}  {url}")
    bad += problem is not None
sys.exit(1 if bad else 0)
