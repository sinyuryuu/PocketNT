#!/usr/bin/env python3
"""Ctrl+C on an ordinary Linux or a Mac, typed at a terminal: python3 scripts/test_ctrl_c.py path/to/pocketnt"""
import os
import pty
import select
import sys
import time

KERNEL = sys.argv[1]
bad = False


def check(name, args, steps, code, texts):
    """Types each key of steps [(after this text shows, keys)]; the program is to end with this code after it has printed the texts."""
    global bad
    pid, fd = pty.fork()
    if pid == 0:
        os.execv(KERNEL, [KERNEL, *args])
    out, seen, steps, end, got = b"", 0, list(steps), time.time() + 25, None
    while time.time() < end:
        if steps and (at := out.find(steps[0][0], seen)) >= 0:
            seen = at + len(steps[0][0])
            time.sleep(0.5)
            os.write(fd, steps.pop(0)[1])
        if select.select([fd], [], [], 0.1)[0]:
            try:
                new = os.read(fd, 4096)
            except OSError:  # the terminal is closed: everybody has ended. macOS says so with nothing to read
                new = b""
            if not new:
                got = os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])
                break
            out += new
    else:
        os.kill(pid, 9)
    good = got == code and not steps and all(t in out for t in texts)
    bad |= not good
    print("ok    " + name if good else f"WRONG {name}: code {got}, not {code}, or not {texts} in:\n{out.decode(errors='replace')}", flush=True)


PING = b"Pinging"  # some systems let nobody but root send pings: no reply, but it goes on for as long
check("Ctrl+C, a program that handles it", ["ping.exe", "-n", "50", "127.0.0.1"], [(PING, b"\x03")], 58, [b"Control-C", b"Packets: Sent"])
check("Ctrl+C, one that does not, as it reads", ["sort.exe"], [(b"[6n", b"line\r"), (b"line", b"\x03")], 58, [])
check("Ctrl+C, in cmd.exe", ["cmd.exe"],
      [(b">", b"ping -n 50 127.0.0.1\r"), (PING, b"\x03"), (b">", b"\x03"), (b">", b"echo still %OS%\r"), (b"still Windows_NT", b"exit 6\r")], 6, [b"Control-C"])
sys.exit(bad)
