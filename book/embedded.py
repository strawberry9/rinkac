#!/usr/bin/env python3
"""Checks that the book and its examples say the same: every file under
examples/ that is a program (.rkc), its output (.out) or the compiler's
messages for it (.err) appears verbatim in a chapter under src/, and
SUMMARY.md lists exactly the chapters that exist.

    python3 -I embedded.py BOOKDIR
"""
import os
import re
import sys


def main(book):
    src = os.path.join(book, "src")
    chapters = {}
    for name in sorted(os.listdir(src)):
        if name.endswith(".md"):
            with open(os.path.join(src, name), encoding="utf-8") as f:
                chapters[name] = f.read()
    problems = 0
    examples = os.path.join(book, "examples")
    for folder, _, names in sorted(os.walk(examples)):
        for name in sorted(names):
            if not name.endswith((".rkc", ".out", ".err")):
                continue
            path = os.path.join(folder, name)
            with open(path, encoding="utf-8") as f:
                text = f.read().strip("\n")
            if text and not any(text in body for body in chapters.values()):
                print("FAIL not in any chapter verbatim: %s" % os.path.relpath(path, book))
                problems += 1
    with open(os.path.join(src, "SUMMARY.md"), encoding="utf-8") as f:
        listed = set(re.findall(r"\]\(([^)]+\.md)\)", f.read()))
    for name in sorted(listed - set(chapters)):
        print("FAIL SUMMARY.md names a missing chapter: %s" % name)
        problems += 1
    for name in sorted(set(chapters) - listed - {"SUMMARY.md"}):
        print("FAIL chapter not in SUMMARY.md: %s" % name)
        problems += 1
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))))
