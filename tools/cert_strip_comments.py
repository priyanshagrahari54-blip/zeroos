#!/usr/bin/env python3
"""Print C/C++/header sources with comments removed, string literals intact.

Used by `tools/cert_lib.sh:require_marker` so a marker string that only
survives in a comment no longer satisfies a stage gate (audit D-04). A naive
sed/awk stripper mangles `//` inside string literals (for example URLs), which
is why this is a small state machine instead.

Usage: python3 tools/cert_strip_comments.py FILE [FILE...]
"""
import sys


def strip(text: str) -> str:
    out = []
    i, n = 0, len(text)
    state = "code"
    while i < n:
        c = text[i]
        if state == "code":
            if c == "/" and i + 1 < n and text[i + 1] == "/":
                state = "line"
                i += 2
                continue
            if c == "/" and i + 1 < n and text[i + 1] == "*":
                state = "block"
                i += 2
                continue
            if c in "\"'":
                quote = c
                out.append(c)
                i += 1
                while i < n:
                    out.append(text[i])
                    if text[i] == "\\" and i + 1 < n:
                        out.append(text[i + 1])
                        i += 2
                        continue
                    if text[i] == quote:
                        i += 1
                        break
                    i += 1
                continue
            out.append(c)
            i += 1
            continue
        if state == "line":
            if c == "\n":
                state = "code"
                out.append(c)
            i += 1
            continue
        if state == "block":
            if c == "*" and i + 1 < n and text[i + 1] == "/":
                state = "code"
                i += 2
                continue
            if c == "\n":
                out.append(c)
            i += 1
            continue
    return "".join(out)


def main(argv):
    for path in argv[1:]:
        with open(path, "r", encoding="utf-8", errors="replace") as handle:
            sys.stdout.write(strip(handle.read()))
        sys.stdout.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
