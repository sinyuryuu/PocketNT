#!/usr/bin/env python3
"""Downloads the Windows image the app uses from Microsoft and checks it.

    scripts/get_windows.py LANGUAGE FILE    (en, zh, de, ...: those in WindowsImage.java)
    scripts/get_windows.py --list           language, address, size and SHA-256 of each, separated by tabs
    scripts/get_windows.py --x64 ...        the same for a computer with an x64 processor

The address and the hash are read from WindowsImage.java, so there is one list only; those for x64 from linux/images-x64.txt.
"""
import hashlib
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SOURCE = ROOT / "app/src/com/pocketnt/app/WindowsImage.java"

args = sys.argv[1:]
text = SOURCE.read_text(encoding="utf-8")
server = re.search(r'SERVER = "([^"]+)"', text)[1]
builds = dict(re.findall(r'(BUILD_\w+) = "([^"]+)"', text))
images = {lang: (f"{server}{ident}/{builds[build]}{culture}.esd", size, sha) for build, lang, ident, culture, size, sha in re.findall(
    r'new WindowsImage\(\w+, (BUILD_\w+), "([\w-]+)", "[^"]+", "[^"]+",\s*"([^"]+)",\s*"([^"]+)",\s*(\d+)L,\s*"(\w{64})"', text)}
if args[:1] == ["--x64"]:
    args.pop(0)
    SOURCE = ROOT / "linux/images-x64.txt"
    images = {lang: tuple(rest) for lang, *rest in (line.split("\t") for line in SOURCE.read_text(encoding="utf-8").splitlines())}
if args == ["--list"]:
    for lang, image in images.items():
        print(lang, *image, sep="\t")
    sys.exit()
language, out = args
if language not in images:
    sys.exit(f"{SOURCE.name} has no image in {language!r}")
url, size, sha = images[language]
subprocess.run(["curl", "-fsS", "--retry", "5", "--retry-all-errors", "-C", "-", "-A", "Android", "-o", out, url], check=True)
with open(out, "rb") as f:
    got = hashlib.file_digest(f, "sha256").hexdigest()
if got != sha:
    sys.exit(f"{out}: SHA-256 is {got}, not {sha}")
print(f"{out}: {size} bytes, as expected")
