#!/usr/bin/env python3
"""signed.py LIB.dylib: every page of the library is what its ad-hoc signature says (iOS kills a process over one that is not)."""
import hashlib
import struct
import sys

data = open(sys.argv[1], 'rb').read()
if struct.unpack_from('<2I', data) != (0xfeedfacf, 0x100000c):
    sys.exit('not an arm64 library')
at, signature = 32, None
for _ in range(struct.unpack_from('<I', data, 16)[0]):
    command, size = struct.unpack_from('<2I', data, at)
    if command == 0x1d:         # LC_CODE_SIGNATURE
        signature = struct.unpack_from('<I', data, at + 8)[0]
    at += size
if signature is None:
    sys.exit('not signed')
magic, _, blobs = struct.unpack_from('>3I', data, signature)
for i in range(blobs):
    directory = signature + struct.unpack_from('>I', data, signature + 16 + 8 * i)[0]
    if struct.unpack_from('>I', data, directory)[0] == 0xfade0c02:
        break
else:
    sys.exit('no code directory')
hashes, _, _, pages, limit = struct.unpack_from('>5I', data, directory + 16)
size, kind, _, shift = struct.unpack_from('4B', data, directory + 36)
bad = [page for page in range(pages) if hashlib.sha256(data[page << shift:min((page + 1) << shift, limit)]).digest()[:size] !=
       data[directory + hashes + page * size:directory + hashes + (page + 1) * size]]
if kind != 2 or limit != signature or pages != (limit + (1 << shift) - 1) >> shift or bad:
    sys.exit('signature wrong: %d of %d pages' % (len(bad), pages))
print('signature right: %d pages' % pages)
