#!/usr/bin/env python3
"""Names in iOS's shared cache (the split one of iOS 27), local ones too.

  csym.py CACHE find REGEX...      where these names are
  csym.py CACHE at ADDRESS...      what is at these addresses (without the slide)
  csym.py CACHE dis ADDRESS [N]    N instructions, the calls with their names (aarch64-linux-gnu-objdump)

CACHE: the directory with dyld_shared_cache_arm64e and its parts. The first time the .symbols file has to be there: the index goes to CACHE/idx,
and the .symbols file (1 GB) may go afterwards.
"""
import glob
import mmap
import os
import re
import struct
import subprocess
import sys
import tempfile

import numpy as np

HERE = sys.argv[1]
INDEX = HERE + '/idx'
NLIST = np.dtype([('name', '<u4'), ('type', 'u1'), ('sect', 'u1'), ('desc', '<u2'), ('value', '<u8')])


def mapped(path):
    with open(path, 'rb') as f:
        return mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)


maps, symbols, header = [], None, None      # (first, size, file, offset)
for path in sorted(glob.glob(HERE + '/dyld_shared_cache_arm64e*')):
    if path.endswith(('.map', '.atlas')):
        continue
    m = mapped(path)
    if m[:7] != b'dyld_v1':
        continue
    if path.endswith('.symbols'):
        symbols = m
        continue
    if path.endswith('arm64e'):
        header = m
    at, count = struct.unpack_from('<2I', m, 16)
    for i in range(count):
        first, size, offset = struct.unpack_from('<3Q', m, at + 32 * i)
        maps.append((first, size, m, offset))


def read(va, size):
    first, _, m, offset = next(x for x in maps if x[0] <= va < x[0] + x[1])
    return m[offset + va - first:offset + va - first + size]


def list_images():
    at, count = struct.unpack_from('<2I', header, 0x1c0)
    out = []
    for i in range(count):
        va, _, _, name, _ = struct.unpack_from('<QQQII', header, at + 32 * i)
        out.append((va, header[name:header.find(b'\0', name)].decode()))
    return sorted(out)


images = list_images()
starts = [va for va, _ in images]


def make_index():
    os.makedirs(INDEX, exist_ok=True)
    values, names, pools = [], [], {}
    with open(INDEX + '/s', 'wb') as out:
        def take(table, base):
            good = (table['type'] & 0xe == 0xe) & (table['value'] != 0)
            values.append(table['value'][good])
            names.append(table['name'][good].astype('u8') + base)
        # the local names, taken out of the images into a file of their own
        local = struct.unpack_from('<Q', symbols, 0x48)[0]
        table, count, strings, size, _, _ = struct.unpack_from('<6I', symbols, local)
        out.write(symbols[local + strings:local + strings + size])
        take(np.frombuffer(symbols, NLIST, count, local + table), 0)
        # each image's own
        for va, _ in images:
            head = read(va, 0x8000)
            at, link, symtab = 32, None, None
            for _ in range(struct.unpack_from('<I', head, 16)[0]):
                command, size = struct.unpack_from('<2I', head, at)
                if command == 0x19 and head[at + 8:at + 24].rstrip(b'\0') == b'__LINKEDIT':
                    vm, _, offset = struct.unpack_from('<3Q', head, at + 24)
                    link = vm - offset
                elif command == 2:
                    symtab = struct.unpack_from('<4I', head, at + 8)
                at += size
            if link is None or symtab is None:
                continue
            pool = link + symtab[2], symtab[3]
            if pool not in pools:
                pools[pool] = out.tell()
                out.write(read(*pool))
            take(np.frombuffer(read(link + symtab[0], symtab[1] * 16), NLIST), pools[pool])
    value, name = np.concatenate(values), np.concatenate(names)
    order = np.argsort(value, kind='stable')
    np.save(INDEX + '/o.npy', name[order])
    np.save(INDEX + '/v.npy', value[order])


if not os.path.exists(INDEX + '/v.npy'):
    make_index()
value, name_at = np.load(INDEX + '/v.npy', mmap_mode='r'), np.load(INDEX + '/o.npy', mmap_mode='r')
pool = mapped(INDEX + '/s')


def name(i):
    at = int(name_at[i])
    return pool[at:pool.find(b'\0', at)].decode('utf-8', 'replace')


def image(va):
    i = int(np.searchsorted(starts, va, 'right')) - 1
    return images[i][1].split('/')[-1] if i >= 0 else '?'


def lookup(va):
    """(image, name, distance)"""
    i = int(np.searchsorted(value, np.uint64(va), 'right')) - 1     # (a plain int would turn the whole table into another type, every time)
    i = int(np.searchsorted(value, value[i], 'left'))
    return image(va), name(i), va - int(value[i])


def selector(va):
    """the message's name, if this is one of iOS 27's stubs (adrp x1, add x1, b _objc_msgSend): the .symbols file has no names for most of them"""
    try:
        page, low = struct.unpack('<2I', read(va, 8))
    except StopIteration:
        return None
    if page & 0x9f00001f != 0x90000001 or low & 0xffc003ff != 0x91000021:
        return None
    pages = (page >> 5 & 0x7ffff) << 2 | page >> 29 & 3
    at = (va & ~0xfff) + ((pages - (pages >> 20 << 21)) << 12) + (low >> 10 & 0xfff)
    return bytes(read(at, 200)).split(b'\0')[0].decode('latin1')


def main():
    what, words = sys.argv[2], sys.argv[3:]
    if what == 'find':
        text = pool[:]
        for word in words:
            wanted = {text.rfind(b'\0', 0, x.start()) + 1 for x in re.finditer(word.encode(), text)}
            for i in np.nonzero(np.isin(name_at, np.array(sorted(wanted), dtype='u8')))[0]:
                print(hex(int(value[i])), name(i), image(int(value[i])))
    elif what == 'at':
        for word in words:
            where, symbol, distance = lookup(int(word, 16))
            print(word, where, symbol, f'+{distance:#x}')
    elif what == 'dis':
        va, count = int(words[0], 16), int(words[1]) if len(words) > 1 else 40
        with tempfile.NamedTemporaryFile() as f:
            f.write(read(va, 4 * count))
            f.flush()
            text = subprocess.run(['aarch64-linux-gnu-objdump', '-D', '-b', 'binary', '-m', 'aarch64', f'--adjust-vma={va:#x}', f.name], capture_output=True, text=True).stdout
        for line in text.split('\n')[7:]:
            call = re.search(r'\t(?:bl|b)\t0x([0-9a-f]+)', line)
            if call:
                sent = selector(int(call[1], 16))
                _, symbol, distance = lookup(int(call[1], 16))
                line += f'   ; [{sent}]' if sent else f'   ; {symbol}+{distance:#x}'
            print(line)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
