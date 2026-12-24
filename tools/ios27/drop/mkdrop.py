#!/usr/bin/env python3
"""mkdrop.py TREE OUT [--delete /PATH]... [--run /PATH]...    A package for `iosfile drop` (sweet-drop.c): TREE is as the root of iOS."""
import argparse
import hashlib
import os
import struct
import time

DELETE, RUN = 0x80000000, 0x40000000
ap = argparse.ArgumentParser()
ap.add_argument('tree')
ap.add_argument('out')
ap.add_argument('--delete', action='append', default=[])
ap.add_argument('--run', action='append', default=[])
a = ap.parse_args()
body, count = bytearray(), 0
for base, folders, names in os.walk(a.tree):
    folders.sort()
    for n in sorted(names):
        path = os.path.join(base, n)
        there = '/' + os.path.relpath(path, a.tree)
        data = open(path, 'rb').read()
        mode = os.stat(path).st_mode & 0o7777 | (RUN if there in a.run else 0)
        body += struct.pack('<IIQ', len(there.encode()), mode, len(data)) + there.encode() + data
        count += 1
for there in a.delete:
    body += struct.pack('<IIQ', len(there.encode()), DELETE, 0) + there.encode()
assert body, 'nothing in it'
number = int(time.time())
with open(a.out, 'wb') as f:
    f.write(struct.pack('<8sQQ', b'SWDROP01', number, len(body)) + hashlib.sha256(body).digest() + bytes(8) + body)
print(f'{a.out}: package {number}, {count} files, {len(a.delete)} to delete, {len(body) >> 10} KiB')
