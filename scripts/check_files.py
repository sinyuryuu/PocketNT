#!/usr/bin/env python3
"""Checks that each of our Windows files says who made it and what it is (scripts/version_rc.sh): virus scanners take files
without that for suspicious.
  scripts/check_files.py FILE..."""
import sys


def missing(data):
    return [w for w in ("CompanyName", "FileDescription", "FileVersion", "OriginalFilename", "ProductName")
            if w.encode("utf-16-le") not in data]


bad = 0
for name in sys.argv[1:]:
    with open(name, "rb") as f:
        lacks = missing(f.read())
    if lacks:
        bad += 1
        print(f"[files] {name} does not say its {', '.join(lacks)}", file=sys.stderr)
print(f"[files] {len(sys.argv) - 1} Windows files, {bad} without a description")
sys.exit(bad != 0)
