#!/usr/bin/env python3
"""keep-uuid.py DYLIB OLD_DYLIB      Gives DYLIB the UUID of OLD_DYLIB and puts its ad hoc signature right again.

The driver's shader cache has the UUID of the running libmali_metal.dylib in every key (mali-metal/src/air.c), so that no shader outlives the compiler
that made it. A new driver whose compiler is the old one's (nothing changed in the AIR front end, NIR or the Bifrost compiler) keeps the 15 thousand
ready-made shaders this way. When the compiler changed: never; make the cache again (cache.sh).
"""
import hashlib
import struct
import sys

UUID, SIGNATURE = 0x1b, 0x1d


def command(data, kind):
    o = 32
    for _ in range(struct.unpack_from('<I', data, 16)[0]):
        c, s = struct.unpack_from('<II', data, o)
        if c == kind:
            return o
        o += s
    raise SystemExit(f'no load command {kind:#x}')


new = bytearray(open(sys.argv[1], 'rb').read())
old = open(sys.argv[2], 'rb').read()
at = command(new, UUID) + 8
was = command(old, UUID) + 8
new[at:at + 16] = old[was:was + 16]

start, _ = struct.unpack_from('<II', new, command(new, SIGNATURE) + 8)
magic, _, count = struct.unpack_from('>III', new, start)
assert magic == 0xfade0cc0, 'no signature'
done = 0
for i in range(count):
    slot, off = struct.unpack_from('>II', new, start + 12 + 8 * i)
    cd = start + off
    if struct.unpack_from('>I', new, cd)[0] != 0xfade0c02:
        continue
    hashes, _, _, slots, limit = struct.unpack_from('>IIIII', new, cd + 16)
    size, kind, _, page = struct.unpack_from('BBBB', new, cd + 36)
    assert kind == 2 and size == 32, 'not SHA-256'
    n = at >> page
    for s in range(slots):
        piece = hashlib.sha256(new[s << page:min((s + 1) << page, limit)]).digest()
        where = cd + hashes + 32 * s
        assert s in (n, (at + 15) >> page) or new[where:where + 32] == piece, f'page {s} was wrong before'
        new[where:where + 32] = piece
    done += 1
assert done, 'no code directory'
open(sys.argv[1], 'wb').write(new)
print(sys.argv[1], 'has', new[at:at + 16].hex())
