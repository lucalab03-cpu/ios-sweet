#!/usr/bin/env python3
"""sync.py FROM TO: TO becomes what FROM is, and a file that is already the same keeps its time (make compiles by time)."""
import filecmp
import os
import shutil
import sys

src, dst = sys.argv[1:3]


def entries(top):
    found = {}
    for here, dirs, files in os.walk(top):
        for name in files + [d for d in dirs if os.path.islink(os.path.join(here, d))]:
            path = os.path.join(here, name)
            found[os.path.relpath(path, top)] = path
    return found


new, old = entries(src), entries(dst)
gone = [n for n in old if n not in new]
for name in gone:
    os.unlink(old[name])
changed = []
for name, path in new.items():
    to = os.path.join(dst, name)
    if os.path.lexists(to):
        if os.path.islink(path) or os.path.islink(to):
            if os.path.islink(path) and os.path.islink(to) and os.readlink(path) == os.readlink(to):
                continue
        elif filecmp.cmp(path, to, shallow=False) and os.stat(path).st_mode == os.stat(to).st_mode:
            continue
        os.unlink(to)
    os.makedirs(os.path.dirname(to), exist_ok=True)
    if os.path.islink(path):
        os.symlink(os.readlink(path), to)
    else:
        shutil.copyfile(path, to)
        shutil.copymode(path, to)
    changed.append(name)
print("sync: %d files, %d new or changed, %d gone" % (len(new), len(changed), len(gone)))
for name in sorted(changed)[:40] if old else []:
    print("sync: %s" % name)
