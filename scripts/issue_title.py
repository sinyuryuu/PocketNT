#!/usr/bin/env python3
"""What a new issue lacks: a title made from its form if it has none, and the label of its version.

    issue_title.py EVENT.json    the event of GitHub Actions; prints JSON: {"title": ..., "label": ...}, each only if needed
    issue_title.py --test
"""
import json
import re
import sys

LONGEST = 100
# What a title may consist of and still say nothing.
EMPTY = re.compile(r"(\s|[^\w]|_|\b(device|program|programs|bug|issue|problem|report|pocketnt|help|help me|test|title|\d+)\b)*", re.I)


def fields(body):
    """The answers of a form, by their headings."""
    out = {}
    for part in re.split(r"^### ", body.replace("\r", ""), flags=re.M)[1:]:
        name, _, text = part.partition("\n")
        text = text.strip()
        out.setdefault(name.strip(), "" if text == "_No response_" else text)
    return out


def line(text):
    """The first line that says something: no log, no link to a file, no code."""
    for one in text.split("\n"):
        one = one.strip()
        if one.startswith("```") or re.match(r"PocketNT \d", one):
            return ""
        one = re.sub(r"!?\[[^\]]*\]\([^)]*\)|<[^>]*>|https?://\S+", "", one).strip(" \t-*#>`")
        if len(re.sub(r"\W", "", one)) >= 3:
            return one
    return ""


def short(text):
    text = " ".join(text.split())
    return text if len(text) <= LONGEST else text[:LONGEST - 1].rsplit(" ", 1)[0] + "…"


def title(old, form):
    if not EMPTY.fullmatch(old):
        return ""
    get = lambda start: next((v for k, v in form.items() if k.startswith(start)), "")
    program = line(get("Program, version"))
    if re.fullmatch(r"(arm|x|x86[-_ ]?)?(64|86|32)([- ]?bit)?", program, re.I):
        program = ""  # only the kind of processor
    if program or get("What you do"):
        return short(": ".join(filter(None, [program, line(get("What you do"))])))
    phone, what, far = line(get("Phone and")), line(get("What happens")), line(get("How far"))
    if what and far in ("Programs run, with problems", "All that I tried works"):
        far = ""  # it adds nothing to what they wrote
    said = ": ".join(filter(None, [far, what]))
    return short(said + (" (" + phone + ")" if phone else "")) if said else ""


def version(form, body):
    stated = next((v for k, v in form.items() if k.startswith("PocketNT version")), "")
    for text, pattern in ((stated, r"\b(0\.\d{1,2}\.\d{1,2})\b"), (body, r"PocketNT[- ](0\.\d{1,2}\.\d{1,2})\b")):
        found = re.search(pattern, text)
        if found:
            return found.group(1)
    return ""


def look(issue):
    body = issue.get("body") or ""
    form = fields(body)
    out = {"title": title(issue["title"], form), "label": version(form, body)}
    return {k: v for k, v in out.items() if v}


def test():
    device = ("### Phone and Android version\n\nONEPLUS A5000, Android 10\n\n### PocketNT version and language of Windows\n\n0.2.9\n\n"
              "### How far does it get?\n\n%s\n\n### What happens\n\n%s\n\n### Log\n\nPocketNT 0.2.8, in id-ID")
    program = "### Program, version, and where to get it\n\nArgus 3\n\n### PocketNT version, language of Windows, phone\n\nnew\n\n" \
              "### What you do, what you expect, what happens\n\nIt closes at once\n\n### Log\n\n[PocketNT-0.2.5-X-1.txt](https://x)"
    dark = "The desktop does not appear"
    cases = [
        ("[Device] ", device % (dark, "[a.txt](https://x/a.txt)"), {"title": dark + " (ONEPLUS A5000, Android 10)", "label": "0.2.9"}),
        ("[Device]", device % ("Programs run, with problems", "Sound is late"), {"title": "Sound is late (ONEPLUS A5000, Android 10)", "label": "0.2.9"}),
        ("[Program]", program, {"title": "Argus 3: It closes at once", "label": "0.2.5"}),
        ("67", device % (dark, "_No response_"), {"title": dark + " (ONEPLUS A5000, Android 10)", "label": "0.2.9"}),
        ("Vertical mode", "please", {}),
        ("用不了加速器", "", {}),
        ("[Device] Techno", device % (dark, ""), {"label": "0.2.9"}),
        ("", None, {}),
    ]
    for old, body, want in cases:
        got = look({"title": old, "body": body})
        assert got == want, (old, got, want)
    print("issue_title: ok")


if __name__ == "__main__":
    if sys.argv[1:] == ["--test"]:
        test()
    else:
        with open(sys.argv[1], encoding="utf-8") as f:
            print(json.dumps(look(json.load(f)["issue"]), ensure_ascii=False))
