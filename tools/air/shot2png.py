#!/usr/bin/env python3
"""air2: the snapshots air writes (/var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt since air4, sweetshot-air-<pid>-<n>.txt
before; SweetMTLDriver airhook::snapshot) as PNG files.

  shot2png.py FETCH-OR-SNAPSHOT.txt OUT-DIR

Reads every "sweetshot-air N: ... WxH kept); BGRA rows top down, zlib, B bytes, base64:" block (in a fetch, or a
single snapshot file) and writes OUT-DIR/<pid>-<n>.png. No third-party modules.
"""
import base64
import os
import re
import struct
import sys
import zlib

HEAD = re.compile(r'^sweetshot-air (\d+): (\S+) pid (\d+), surface (\d+) .*?\((\d+)x(\d+) kept\); BGRA rows top down, zlib, (\d+) bytes')


def png(path, w, h, bgra):
    rows = bytearray()
    for y in range(h):
        rows.append(0)
        line = bgra[y * w * 4:(y + 1) * w * 4]
        for x in range(w):
            b, g, r, a = line[x * 4:x * 4 + 4]
            rows += bytes((r, g, b))
    def chunk(kind, data):
        c = struct.pack('>I', len(data)) + kind + data
        return c + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n')
        f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b'IDAT', zlib.compress(bytes(rows), 6)))
        f.write(chunk(b'IEND', b''))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    os.makedirs(sys.argv[2], exist_ok=True)
    lines = open(sys.argv[1], encoding='utf-8', errors='replace').read().splitlines()
    i = made = 0
    while i < len(lines):
        m = HEAD.match(lines[i])
        i += 1
        if not m:
            continue
        n, proc, pid, surface, w, h, zlen = m.groups()
        text = []
        while i < len(lines) and re.fullmatch(r'[A-Za-z0-9+/=]+', lines[i] or '-'):
            text.append(lines[i])
            i += 1
        try:
            raw = zlib.decompress(base64.b64decode(''.join(text)))
        except Exception as e:  # a cut snapshot: said, and the next one read
            print('snapshot %s of %s %s: %s' % (n, proc, pid, e))
            continue
        w, h = int(w), int(h)
        if len(raw) < w * h * 4:
            print('snapshot %s of %s %s: %d bytes for %dx%d' % (n, proc, pid, len(raw), w, h))
            continue
        out = os.path.join(sys.argv[2], '%s-%s.png' % (pid, n))
        png(out, w, h, raw)
        made += 1
        print('%s: %s pid %s surface %s, %dx%d' % (out, proc, pid, surface, w, h))
    print('%d snapshot(s)' % made)


if __name__ == '__main__':
    main()
