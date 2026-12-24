#!/usr/bin/env python3
"""pack.py IMAGE OUT [--piece MIB]     A volume of mkhfs.py (without --card) as OUT.00, OUT.01, ...: compressed, for "iosfile fill FILE OUT.*" on the phone.

Only the blocks that the volume's own map calls used are in the parts; the others keep whatever the card had there, as in any file system. The form of a
part is struct part and struct record of tools/iosfile/iosfile.c. The parts hold Apple's files: not for git, not for CI.
"""
import argparse
import binascii
import concurrent.futures
import mmap
import os
import struct

import zstandard

BLOCK, RECORD = 4096, 2048


def used_runs(image, blocks):
    """The runs of blocks in use, from HFS+'s allocation file, cut at RECORD blocks."""
    head = image[1024:1536]
    assert head[:2] in (b'H+', b'HX') and struct.unpack_from('>I', head, 40)[0] == BLOCK
    total = struct.unpack_from('>I', head, 44)[0]
    assert total == blocks
    size, _, _, *extents = struct.unpack_from('>QII16I', head, 112)
    bitmap = b''.join(image[a * BLOCK:(a + n) * BLOCK] for a, n in zip(extents[::2], extents[1::2]))[:size]
    runs, start, block = [], None, 0
    for byte in bitmap[:(total + 7) // 8]:
        if byte in (0, 255):
            if (byte == 255) != (start is not None):
                if byte:
                    start = block
                else:
                    runs.append((start, block))
                    start = None
            block += 8
            continue
        for bit in range(7, -1, -1):
            if (byte >> bit & 1) != (start is not None):
                if start is None:
                    start = block
                else:
                    runs.append((start, block))
                    start = None
            block += 1
    if start is not None:
        runs.append((start, total))
    out = []
    for a, b in runs:
        b = min(b, total)
        while a < b:
            n = min(b - a, RECORD)
            out.append((a, n))
            a += n
    return out


def squeeze(job):
    block, blocks = job
    data = image[block * BLOCK:(block + blocks) * BLOCK]
    packed = zstandard.ZstdCompressor(level=a.level).compress(data)
    return struct.pack('<4I', block, blocks, len(packed), binascii.crc32(data)) + packed, blocks


ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('image')
ap.add_argument('out')
ap.add_argument('--piece', type=int, default=380, metavar='MIB')
ap.add_argument('--level', type=int, default=9)
a = ap.parse_args()
fd = open(a.image, 'rb')
image = mmap.mmap(fd.fileno(), 0, access=mmap.ACCESS_READ)
assert len(image) % BLOCK == 0
blocks = len(image) // BLOCK
jobs = used_runs(image, blocks)
# many small runs: one record each would be mostly heads, so runs with little between them go as one
joined = []
for start, n in jobs:
    if joined and start - sum(joined[-1]) <= 16 and start + n - joined[-1][0] <= RECORD:
        joined[-1] = (joined[-1][0], start + n - joined[-1][0])
    else:
        joined.append((start, n))
ident, names, part, size, records, done = os.urandom(16), [], None, 0, 0, 0
counts = []


def finish():
    if part:
        part.close()
        counts.append(records)


with concurrent.futures.ProcessPoolExecutor(os.cpu_count()) as pool:
    for i in range(0, len(joined), 256):
        for data, n in pool.map(squeeze, joined[i:i + 256], chunksize=4):
            if part is None or size + len(data) > a.piece << 20:
                finish()
                names.append(f'{a.out}.{len(names):02d}')
                part, size, records = open(names[-1], 'wb'), 56, 0
                part.write(bytes(56))
            part.write(data)
            size, records, done = size + len(data), records + 1, done + n
finish()
for i, name in enumerate(names):
    with open(name, 'r+b') as f:
        f.write(struct.pack('<8s16s4I2Q', b'SWEETPK1', ident, i, len(names), counts[i], 0, blocks, done))
print(f'{len(names)} parts, {sum(map(os.path.getsize, names)) >> 20} MiB for {done >> 8} MiB of {blocks >> 8}')
