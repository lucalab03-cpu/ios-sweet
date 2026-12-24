#!/usr/bin/env python3
"""errors.py LOG: what a kept-going (make -k) build says is wrong, each once, short enough to read in the job's log."""
import re
import sys

text = open(sys.argv[1], errors="replace").read()
text = re.sub(r"\x1b\[[0-9;]*m", "", text)
text = text.split("== AGAIN, ONE FILE AT A TIME")[-1]
lines = text.splitlines()
seen = set()
count = 0
print("== the last lines")
print("\n".join(line[:400] for line in lines[-25:]))
print("== what the compiler and the linker say")
i = 0
while i < len(lines):
    line = lines[i]
    if re.search(r": (fatal )?error: |^Undefined symbols|^duplicate symbol|^ld: (?!warning)|No rule to make|: No such file or directory", line):
        key = re.sub(r"^.*/(?=(bsd|osfmk|iokit|libkern|pexpert|security|san|libsa|EXTERNAL_HEADERS|EXPORT_HDRS)/)", "", line)
        if key not in seen:
            seen.add(key)
            count += 1
            if count <= 700:
                print(key[:500])
                more = 400 if line.startswith(("Undefined", "duplicate")) else 2 if "error:" in line else 0
                for extra in lines[i + 1:i + 1 + more]:
                    if more == 400 and not extra.startswith((" ", "\t")):
                        break
                    print("    " + extra.strip()[:300])
    i += 1
print("== %d different" % count)
