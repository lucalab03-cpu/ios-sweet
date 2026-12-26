#!/usr/bin/env python3
"""Objective-C objects of a program inside a running guest: how many there are of each class, and what one of them holds.

  guestobj.py RAM KERNEL-DIR CACHE PROCESS count FRAMEWORK REGEX...    objects of a framework's classes whose names match (FRAMEWORK: SpringBoardHome)
  guestobj.py RAM KERNEL-DIR CACHE PROCESS show ADDRESS...             the words of the object there, with the classes of what they point at

RAM, KERNEL-DIR and CACHE as in guestps.py and csym.py (the guest's memory as a file, the kernel with its symbols, the cache as Apple ships it). "count" looks for
isa words with a retain count in the whole memory, so other programs' objects of the same class are in the number, and the addresses it gives are the file's.
Reads only; 5 GB take about 5 seconds.
"""
import collections
import contextlib
import io
import os
import re
import runpy
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
RAM, KERNEL, CACHE, PROCESS, WHAT = sys.argv[1:6]
ASK = sys.argv[6:]
PTR = 0x7ffffffff8


def quiet(path, argv, until=None):
    """The names a sibling tool has made, run without its output (until: only up to this line of it)."""
    sys.argv = argv
    with contextlib.redirect_stdout(io.StringIO()):
        if until is None:
            return runpy.run_path(path)
        with open(path) as f:
            text = f.read()
        names = {'__name__': 'part', '__file__': path}
        exec(compile(text[:text.index(until)], path, 'exec'), names)
        return names


cache = quiet(HERE + '/csym.py', ['csym.py', CACHE, 'at', '0x180000000'])
guest = quiet(HERE + '/guestps.py', ['guestps.py', RAM, KERNEL, CACHE, PROCESS], 'for pid, name, ttep, info, threads in found')
_, _, TTEP, INFO, _ = guest['found'][0]


def user(va, n):
    out = b''
    while len(out) < n:
        d = guest['user'](TTEP, va + len(out), min(16 - (va + len(out)) % 16, n - len(out)))
        if not d:
            raise LookupError(hex(va))
        out += d
    return out


def word(va):
    return struct.unpack('<Q', user(va, 8))[0]


def class_of(isa):
    c = isa & PTR
    ro = word(c + 32) & PTR
    if struct.unpack('<I', user(ro, 4))[0] >> 31:                # realized: class_rw_t, whose second word is class_ro_t or (bit 0) an extension that begins with it
        x = word(ro + 8)
        ro = word(x & ~1 & (1 << 39) - 1) & PTR if x & 1 else x & PTR
    name = user(word(ro + 24) & (1 << 39) - 1, 64).split(b'\0')[0].decode('ascii')
    if not re.fullmatch(r'[\w.$]+', name):
        raise LookupError(name)
    return name


def show(va):
    try:
        name = class_of(word(va))
    except LookupError as e:                                   # its class's page is not mapped at this moment
        name = f'(class at {word(va) & PTR:#x}, {e} not mapped)'
    print(f'{va:#x} {name}')
    for i in range(64):
        x = word(va + 8 * i)
        note = ''
        if 1 << 32 <= x < 6 << 30 and not x & 7:
            with contextlib.suppress(LookupError, UnicodeDecodeError, TypeError):
                note = class_of(word(x))
        elif x:
            f = struct.unpack('<d', struct.pack('<Q', x))[0]
            note = f'{f:.6g}' if 1e-3 < abs(f) < 1e6 else ''
        if x:
            print(f'  {8 * i:4} {x:#18x} {note}')


def classes(framework, patterns):
    """{unslid address: name} from __objc_classlist, whose pointers are the cache's own (34 bits on top of its start)."""
    read = cache['read']
    at = lambda v: 0x180000000 + (v & 0x3ffffffff)  # noqa: E731
    ptr = lambda a: struct.unpack('<Q', read(a, 8))[0]  # noqa: E731
    head = next(a for a, p in cache['images'] if p.endswith(f'/{framework}.framework/{framework}'))
    text, k, out = read(head, 0x8000), 32, {}
    for _ in range(struct.unpack_from('<I', text, 16)[0]):
        command, size = struct.unpack_from('<II', text, k)
        for s in range(struct.unpack_from('<I', text, k + 64)[0] if command == 0x19 else 0):
            if text[k + 72 + 80 * s:][:16] == b'__objc_classlist':
                a, n = struct.unpack_from('<QQ', text, k + 72 + 80 * s + 32)
                for v in struct.unpack(f'<{n // 8}Q', read(a, n)):
                    name = read(at(ptr(at(ptr(at(v) + 32) & ~7) + 24)), 120).split(b'\0')[0].decode('latin1')
                    if any(re.search(p, name) for p in patterns):
                        out[at(v)] = name
        k += size
    return out


def count(framework, patterns):
    info = struct.unpack('<40Q', user(INFO, 320))
    slide = next((x for x in info[15:30] if 0x4000 < x < 1 << 32 and not x & 0x3fff), 0)
    known = {a + slide: n for a, n in classes(framework, patterns).items()}
    want = np.array(sorted(known), dtype='u8')
    ram = np.memmap(RAM, dtype='<u8', mode='r')
    seen = collections.defaultdict(list)
    for j in range(0, len(ram), 1 << 22):
        part = np.asarray(ram[j:j + (1 << 22)])
        if not part[::512].any():
            continue
        c = part & np.uint64(PTR)
        p = np.minimum(np.searchsorted(want, c), len(want) - 1)
        for x in np.nonzero((want[p] == c) & (part & np.uint64(1) == 1) & (part >> np.uint64(55) != 0))[0]:
            seen[known[int(c[x])]].append(8 * (j + int(x)))
    for name in sorted(known.values()):
        where = seen.get(name, [])
        print(f'{len(where):6} {name} {" ".join(hex(w) for w in where[:4])}')


if WHAT == 'show':
    for a in ASK:
        show(int(a, 0))
else:
    count(ASK[0], ASK[1:])
