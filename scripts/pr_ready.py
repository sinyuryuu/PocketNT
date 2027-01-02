#!/usr/bin/env python3
"""Says of pull requests whether they may be merged yet: finished by their authors, and passed by the CI. Needs gh, signed in.

  scripts/pr_ready.py 1739 1740        these; without numbers all that are open
  scripts/pr_ready.py --quiet-hours 0  does not wait after the last commit, as when the author has said that it is finished

The exit code is 1 if one of those named is not ready. It only reads, and prints the commit that was looked at, for `gh pr merge --match-head-commit`.
"""
import argparse
import datetime
import json
import re
import subprocess
import sys

REPO = "everettjf/PocketNT"
FIELDS = "number,title,author,isDraft,state,commits,headRefOid,statusCheckRollup,reviewDecision,mergeable"
NEEDED = {"checks", "apk", "desktop (arm64)", "desktop (x64)", "windows (arm64)", "windows (x64)", "linux (arm64)", "linux (x64)"}


def gh(*args):
    return json.loads(subprocess.run(["gh", *args, "-R", REPO], check=True, capture_output=True, text=True).stdout)


def reasons(pr, quiet_hours, now):
    """Why it has to wait; nothing if it does not."""
    why = []
    if pr["state"] != "OPEN":
        why.append(pr["state"].lower())
    if pr["isDraft"] or re.search(r"\bWIP\b|work in progress|do not merge|don't merge", pr["title"], re.I):
        why.append("its author is not finished (draft)")
    if pr["reviewDecision"] == "CHANGES_REQUESTED":
        why.append("changes were asked for")
    if pr["mergeable"] == "CONFLICTING":
        why.append("conflicts with main")
    last = datetime.datetime.fromisoformat(pr["commits"][-1]["committedDate"].replace("Z", "+00:00"))
    hours = (now - last).total_seconds() / 3600
    if hours < quiet_hours:
        why.append(f"last commit {hours:.1f} hours ago, more may come")
    found = {c.get("name") or c.get("context"): (c.get("conclusion") or c.get("state") or c.get("status") or "").upper() for c in pr["statusCheckRollup"]}
    if not found:
        return why + ["CI has not run: a new contributor's run has to be approved first"]
    failed = sorted(n for n, r in found.items() if r in ("FAILURE", "ERROR", "CANCELLED", "TIMED_OUT", "ACTION_REQUIRED", "STARTUP_FAILURE"))
    passed = {n for n, r in found.items() if r in ("SUCCESS", "SKIPPED", "NEUTRAL")}
    if failed:
        why.append("CI failed: " + ", ".join(failed))
    if waits := sorted((NEEDED | found.keys()) - passed - set(failed)):
        why.append("CI not done: " + ", ".join(waits))
    return why


def test():
    now = datetime.datetime(2027, 1, 2, 12, tzinfo=datetime.timezone.utc)
    good = {"number": 1, "title": "x", "isDraft": False, "state": "OPEN", "reviewDecision": "", "mergeable": "MERGEABLE",
            "commits": [{"committedDate": "2027-01-01T12:00:00Z"}], "statusCheckRollup": [{"name": n, "conclusion": "SUCCESS"} for n in NEEDED]}
    assert reasons(good, 6, now) == []
    assert reasons(good | {"isDraft": True}, 6, now)
    assert reasons(good | {"title": "[WIP] x"}, 6, now)
    assert reasons(good | {"statusCheckRollup": []}, 6, now)
    assert reasons(good | {"statusCheckRollup": good["statusCheckRollup"][1:]}, 6, now)
    assert reasons(good | {"statusCheckRollup": [{"name": "apk", "conclusion": "FAILURE"}]}, 6, now)
    assert reasons(good | {"commits": [{"committedDate": "2027-01-02T10:00:00Z"}]}, 6, now)
    assert reasons(good | {"commits": [{"committedDate": "2027-01-02T10:00:00Z"}]}, 0, now) == []
    print("[pr] ok")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("numbers", nargs="*")
    p.add_argument("--quiet-hours", type=float, default=6)
    p.add_argument("--test", action="store_true")
    a = p.parse_args()
    if a.test:
        return test()
    now = datetime.datetime.now(datetime.timezone.utc)
    numbers = a.numbers or [str(x["number"]) for x in gh("pr", "list", "--limit", "200", "--json", "number")]
    waiting = 0
    for n in numbers:
        pr = gh("pr", "view", n, "--json", FIELDS)
        why = reasons(pr, a.quiet_hours, now)
        waiting += bool(why)
        print(f"{'wait ' if why else 'READY'} #{pr['number']} {pr['headRefOid'][:10]} {pr['author']['login']}: {'; '.join(why) or pr['title']}", flush=True)
    return bool(a.numbers) and waiting != 0


sys.exit(main())
