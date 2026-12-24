#!/usr/bin/env python3
"""hfsget.py IMAGE [PATH [OUT]]     Reads an HFS+ volume (bare, or the partition "ios27" of a card), also while QEMU runs on it, with what its journal holds.

Without PATH: the whole list. PATH a directory: its list. PATH a file: to OUT or to the screen. A PATH that ends in * takes every file that begins so (OUT a directory).
"""
import mmap
import os
import struct
import sys

f = open(sys.argv[1], 'rb')
data = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
base = 0
if data[512:520] == b'EFI PART':
    base = struct.unpack_from('<Q', data, 1024 + 32)[0] * 512
head = data[base + 1024:base + 1536]
size = struct.unpack_from('>I', head, 40)[0]


def fork(at, where):
    length, _, _, *e = struct.unpack_from('>QII16I', where, at)
    return length, [(e[i], e[i + 1]) for i in range(0, 16, 2) if e[i + 1]]


def journal():
    """What the journal holds and is not in its place yet, as the kernel's replay_journal() takes it (hfs_journal.c): {sector of 512: bytes}."""
    out = {}
    if not struct.unpack_from('>I', head, 4)[0] & 0x2000:
        return out
    info = base + struct.unpack_from('>I', head, 12)[0] * size
    first, whole = struct.unpack_from('>QQ', data, info + 36)
    first += base

    def checksum(b):
        c = 0
        for x in b:
            c = (c << 8 ^ c + x) & 0xffffffff
        return c ^ 0xffffffff

    magic, _, start, end, whole, block, _, header, _ = struct.unpack_from('<IIqqqiIiI', data, first)
    if magic != 0x4a4e4c78 or start == end or not 512 <= header < whole <= 1 << 30 or not 512 <= block < whole:
        return out

    def around(at, n):
        part = data[first + at:first + min(at + n, whole)]
        return part + data[first + header:first + header + n - len(part)]

    def wrap(at):
        return at if at < whole else header + at - whole

    at, last, past = wrap(start), 0, False
    while True:                                                     # also past "end", as long as the numbers go on
        b = around(at, block)
        if checksum(b[:8] + bytes(4) + b[12:32]) != struct.unpack_from('<I', b, 8)[0]:
            break
        room, count, used = struct.unpack_from('<HHi', b)
        number = struct.unpack_from('<I', b, 28)[0]
        if not 0 < count <= room or 16 + 16 * count > block or used <= 0 or last and number and number not in (last, last + 1) or past and not number:
            break
        last, to = number, wrap(at + block)
        for i in range(1, count):
            place, n = struct.unpack_from('<qi', b, 16 + 16 * i)
            if place != -1:
                body = around(to, n)
                for k in range(0, n, 512):
                    out[(place * header + k) // 512] = body[k:k + 512]
            to = wrap(to + n)
        at = wrap(at + used)
        past = past or at == wrap(end)
    return out


late = {}


def read(length, extents):
    out = bytearray()
    for a, n in extents:
        first, last = a * size // 512, (a + n) * size // 512
        piece = bytearray(data[base + a * size:base + (a + n) * size])
        for s in range(first, last) if last - first < len(late) else [s for s in late if first <= s < last]:
            if s in late:
                piece[(s - first) * 512:(s - first + 1) * 512] = late[s]
        out += piece
    return bytes(out[:length])


def records(tree):
    node = struct.unpack_from('>H', tree, 14 + 18)[0]
    at = struct.unpack_from('>I', tree, 14 + 10)[0]                 # the first leaf
    while at:
        n = tree[at * node:(at + 1) * node]
        after, _, kind, _, count = struct.unpack_from('>IIbBH', n, 0)
        assert kind == -1
        for i in range(count):
            a = struct.unpack_from('>H', n, node - 2 * (i + 1))[0]
            key = struct.unpack_from('>H', n, a)[0]
            yield n[a + 2:a + 2 + key], n[a + 2 + key + (key & 1):]
        at = after


late = journal()
head = b''.join(late.get(s, data[base + s * 512:base + (s + 1) * 512]) for s in (2, 3))[:512]

more = {}
for key, value in records(read(*fork(192, head))):
    kind, _, ident, start = struct.unpack_from('>BBII', key)
    if kind == 0:
        e = struct.unpack_from('>16I', value)
        more.setdefault(ident, []).append((start, [(e[i], e[i + 1]) for i in range(0, 16, 2) if e[i + 1]]))
names, files = {}, {}
length, extents = fork(272, head)
for _, e in sorted(more.get(4, [])):
    extents += e
links = {}
for key, value in records(read(length, extents)):
    parent, n = struct.unpack_from('>IH', key)
    kind = struct.unpack_from('>H', value)[0]
    if kind in (1, 2):
        ident = struct.unpack_from('>I', value, 8)[0]
        name = key[6:6 + 2 * n].decode('utf-16-be', 'replace').replace(':', '/')
        names[ident] = (parent, name)
        if kind == 2:
            files[ident] = (struct.unpack_from('>H', value, 42)[0], value[48:56], struct.unpack_from('>I', value, 44)[0], fork(88, value), struct.unpack_from('>I', value, 16)[0])


def path(ident):
    out = []
    while ident != 2 and ident in names:
        ident, name = names[ident]
        out.append(name)
    return '/' + '/'.join(reversed(out))


where = {path(i): i for i in names}
private = next((i for i, (p, n) in names.items() if p == 2 and 'HFS+ Private Data' in n and i not in files), None)


def content(ident):
    mode, kind, special, (length, extents), _ = files[ident]
    if kind == b'hlnkhfs+':
        return content(next(i for i, (p, n) in names.items() if p == private and n == f'iNode{special}'))
    for _, e in sorted(more.get(ident, [])):
        extents = extents + e
    return read(length, extents)


want = sys.argv[2].rstrip('/') if len(sys.argv) > 2 else ''
if want.endswith('*'):
    for p in sorted(where):
        if p.startswith(want[:-1]) and where[p] in files:
            out = os.path.join(sys.argv[3], os.path.basename(p))
            open(out, 'wb').write(content(where[p]))
            print(out)
elif want and where.get(want) in files:
    body = content(where[want])
    open(sys.argv[3], 'wb').write(body) if len(sys.argv) > 3 else sys.stdout.buffer.write(body)
else:
    assert not want or want in where, f'{want}: not there'
    for p in sorted(where):
        if p.startswith(want + '/'):
            i = where[p]
            print(f'{files[i][3][0] if i in files else "-":>12} {files[i][4] - 2082844800 if i in files else "":>11} {p}')
