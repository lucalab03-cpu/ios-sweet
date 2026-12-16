#!/usr/bin/env python3
"""air30: the window server's pipeline recipes said in fetches, merged into tools/air/rwm-recipes.txt.

  python3 tools/air/merge-recipes.py air_fetchNN.txt [more fetches or sweetair.log files ...]

backboardd (air) says every CoreAnimation pipeline it had to build at a draw as "rwr backboardd.orig N K/M text"
lines in sweetair.log (recipes.cpp, say_recipe: pieces of one recipe, N its number in that process). The pieces are put
back together per process (pid) and recipe, and each whole text (label, shape, functions and constants) not yet in the
file is added to its [backboardd.orig] section, in the order first seen. The warm-up (rwm_warm_load) builds each of
them on a thread of its own when backboardd starts, and a draw that asks for one with the same constants takes it
instead of building it (25-260 ms each on the drawing thread). Recipes with a piece missing (the fetch keeps the last
1 MB of the log) are left out. The file holds the plain format only; the driver reads 512 recipes at most and lines of
up to 8191 characters (air21).
"""
import os, re, sys

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rwm-recipes.txt')
PROC = 'backboardd.orig'
MAX_RECIPES, MAX_LINE = 512, 8191
line_re = re.compile(r'\[(\S+) (\d+)\] rwr (\S+) (\d+) (\d+)/(\d+) (.*)$')


def main(logs):
    head, known = [], []
    section = None
    for l in open(OUT, encoding='utf-8'):
        l = l.rstrip('\n')
        if not l or l.startswith('#'):
            if section is None:
                head.append(l)
            continue
        if l.startswith('['):
            section = l[1:].split(']')[0]
            if section != PROC:
                sys.exit(f'{OUT}: section [{section}]: only [{PROC}] is read by this tool')
            continue
        if l.startswith('=') or section is None:
            sys.exit(f'{OUT}: not the plain format: {l[:60]}')
        known.append(l)
    before = len(known)
    for log in logs:
        pieces = {}
        for raw in open(log, 'rb'):
            m = line_re.search(raw.decode('utf-8', 'replace').rstrip('\r\n'))
            if m and m.group(3) == PROC:
                pieces.setdefault((m.group(2), int(m.group(4))), {})[int(m.group(5))] = (int(m.group(6)), m.group(7))
        new = partial = 0
        for _, parts in sorted(pieces.items()):
            total = next(iter(parts.values()))[0]
            if sorted(parts) != list(range(1, total + 1)):
                partial += 1
                continue
            r = ''.join(parts[k][1] for k in range(1, total + 1))
            if ' ' not in r or not r.startswith('com.apple.coreanimation.draw.') or len(r) > MAX_LINE:
                partial += 1
                continue
            if r not in known:
                known.append(r)
                new += 1
        print(f'{log}: {len(pieces)} recipes said, {new} new, {partial} with a piece missing', file=sys.stderr)
    if len(known) > MAX_RECIPES:
        sys.exit(f'{len(known)} recipes: the driver reads {MAX_RECIPES} at most')
    with open(OUT, 'w', encoding='utf-8') as f:
        f.write('\n'.join(head).rstrip('\n') + '\n')
        f.write(f'[{PROC}]\n')
        for r in known:
            f.write(r + '\n')
    print(f'{OUT}: {before} -> {len(known)} recipes', file=sys.stderr)


if __name__ == '__main__':
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    main(sys.argv[1:])
