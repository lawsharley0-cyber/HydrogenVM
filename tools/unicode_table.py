#!/usr/bin/env python3
"""Writes src/runtime/android/dex/UnicodeTable.inc from Python's own copy of the Unicode data.

Each line entry covers characters of one kind: first, last, Java's Character.getType() number,
what to add for upper case, what to add for lower case. Only the first 65,536 characters are in it.
"""
import sys
import unicodedata as u

KIND = {"Cn": 0, "Lu": 1, "Ll": 2, "Lt": 3, "Lm": 4, "Lo": 5, "Mn": 6, "Me": 7, "Mc": 8, "Nd": 9, "Nl": 10, "No": 11,
        "Zs": 12, "Zl": 13, "Zp": 14, "Cc": 15, "Cf": 16, "Co": 18, "Cs": 19, "Pd": 20, "Ps": 21, "Pe": 22, "Pc": 23,
        "Po": 24, "Sm": 25, "Sc": 26, "Sk": 27, "So": 28, "Pi": 29, "Pf": 30}


def step(c, other):
    if c == 0x130 and other != chr(c):
        return 0x69 - c   # the dotted capital I of Turkish
    return ord(other) - c if len(other) == 1 and ord(other) < 0x10000 else 0


def entry(c):
    # one character always: what becomes two letters (the German sharp s) is not in the table
    return KIND[u.category(chr(c))], step(c, chr(c).upper()), step(c, chr(c).lower())


rows, start, kind = [], 0, entry(0)
for c in range(1, 0x10001):
    now = entry(c) if c < 0x10000 else None
    if now != kind:
        if kind[0]:
            rows.append("{%d,%d,%d,%d,%d}," % (start, c - 1, *kind))
        start, kind = c, now
lines, line = ["// Made by tools/unicode_table.py from Unicode %s. Do not edit." % u.unidata_version], ""
for row in rows:
    if len(line) + len(row) > 150:
        lines.append(line)
        line = ""
    line += row
open(sys.argv[1] if len(sys.argv) > 1 else "src/runtime/android/dex/UnicodeTable.inc", "w").write("\n".join(lines + [line]) + "\n")
