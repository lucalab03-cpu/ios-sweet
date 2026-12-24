#!/usr/bin/env python3
"""A case-sensitive, journaled HFS+ volume out of a directory, on a Linux without the hfsplus module (and without root for the volume).

  mkhfs.py DIRECTORY IMAGE --size MIB [--label NAME] [--also FILE=/PATH[,/PATH...]]... [--also-dir DIR=/PATH[,/PATH...]]...
           [--card]

mkfs.hfsplus makes the empty volume (header, journal, room for the trees); the files' blocks, the catalogue, the attributes and the bitmap are
written here, every file in one piece. Owners, modes, times, symbolic links and hard links (with XNU's chain of them) are the directory's.
--card: IMAGE is a whole card, with a partition table and one partition "ios27" for the volume, 8 MiB longer than it (the kernel keeps its log
there): what tools/qemu-sweet.py --card starts from.
--also puts a file of elsewhere at PATH, and under more names as hard links; --also-dir every file of a directory (the shared cache).
Afterwards: fsck.hfsplus -n -f IMAGE.
"""
import argparse
import os
import stat
import struct
import subprocess
import sys
import tempfile
import unicodedata
import uuid
import zlib

EPOCH = 2082844800      # 1904 to 1970
BLOCK = 4096
PRIVATE = '\0\0\0\0HFS+ Private Data'
ROOT_PARENT, ROOT = 1, 2


def name16(name):
    """A file name as the volume has it: decomposed (what Apple's table leaves whole stays whole), ':' for '/', UTF-16."""
    out = []
    for c in name.replace(':', '/'):
        o = ord(c)
        out.append(c if 0x2000 <= o <= 0x2fff or 0xf900 <= o <= 0xfaff or 0x2f800 <= o <= 0x2faff else unicodedata.normalize('NFD', c))
    return ''.join(out).encode('utf-16-be')


class Item:
    __slots__ = ('id', 'parent', 'name', 'mode', 'uid', 'gid', 'flags', 'mtime', 'size', 'source', 'target', 'children', 'folders', 'links', 'start',
                 'blocks', 'inode', 'prev', 'next')

    def __init__(self, parent, name, mode, uid=0, gid=0, mtime=0, size=0, source=None, target=None):
        self.id = 0
        self.parent, self.name, self.mode, self.uid, self.gid, self.mtime = parent, name, mode, uid, gid, int(mtime)
        self.size, self.source, self.target = size, source, target
        self.children, self.folders, self.links, self.start, self.blocks = 0, 0, None, 0, 0
        self.inode, self.prev, self.next = None, 0, 0


class Tree:
    """A B-tree, written in one go from its sorted records into the (empty) one mkfs made."""

    def __init__(self, f, offset, size, fill=0.9):
        self.f, self.offset, self.size = f, offset, size
        f.seek(offset)
        self.head = bytearray(f.read(BLOCK * 8))
        self.node = struct.unpack_from('>H', self.head, 14 + 18)[0]
        self.head = self.head[:self.node]
        self.total = size // self.node
        self.limit = int((self.node - 14) * fill)
        self.next = 1 + self.maps()

    def maps(self):
        """Nodes for the rest of the map of used nodes, behind the header's part of it."""
        first = (self.node - 14 - 106 - 128 - 8) * 8
        each = (self.node - 14 - 4 - 2) * 8
        return max(0, -(-(self.total - first) // each))

    def level(self, records, kind, height):
        """records: (key, data) -> [(first key, node number)]"""
        out, node, used, nodes = [], [], 0, []
        for key, data in records:
            size = len(key) + len(data)
            size += size & 1
            if node and used + size + 2 * (len(node) + 2) > self.limit:
                nodes.append(node)
                node, used = [], 0
            node.append((key, data))
            used += size
        if node:
            nodes.append(node)
        first = self.next
        self.next += len(nodes)
        assert self.next <= self.total, 'the tree is too small'
        for i, node in enumerate(nodes):
            number = first + i
            blob = bytearray(self.node)
            struct.pack_into('>IIbBHH', blob, 0, number + 1 if i + 1 < len(nodes) else 0, number - 1 if i else 0, kind, height, len(node), 0)
            at = 14
            for k, (key, data) in enumerate(node):
                struct.pack_into('>H', blob, self.node - 2 * (k + 1), at)
                blob[at:at + len(key) + len(data)] = key + data
                at += len(key) + len(data)
                at += at & 1
            struct.pack_into('>H', blob, self.node - 2 * (len(node) + 1), at)
            self.f.seek(self.offset + number * self.node)
            self.f.write(blob)
            out.append((node[0][0], number))
        return out

    def write(self, records):
        n = len(records)
        depth, root, first, last = 0, 0, 0, 0
        if n:
            level = self.level(records, -1, 1)
            depth, first, last = 1, level[0][1], level[-1][1]
            while len(level) > 1:
                depth += 1
                level = self.level([(key, struct.pack('>I', number)) for key, number in level], 0, depth)
            root = level[0][1]
        maps = self.maps()
        struct.pack_into('>HIIII', self.head, 14, depth, root, n, first, last)
        struct.pack_into('>II', self.head, 14 + 22, self.total, self.total - self.next)
        struct.pack_into('>I', self.head, 0, 1 if maps else 0)
        bits = bytearray(b'\xff' * (self.next // 8))
        if self.next % 8:
            bits.append(0xff << (8 - self.next % 8) & 0xff)
        room = self.node - 14 - 106 - 128 - 8
        at = 14 + 106 + 128
        self.head[at:at + room] = bits[:room].ljust(room, b'\0')
        bits = bits[room:]
        self.f.seek(self.offset)
        self.f.write(self.head)
        each = self.node - 14 - 4 - 2
        for i in range(maps):
            blob = bytearray(self.node)
            struct.pack_into('>IIbBHH', blob, 0, i + 2 if i + 1 < maps else 0, i, 2, 0, 1, 0)
            blob[14:14 + each] = bits[:each].ljust(each, b'\0')
            bits = bits[each:]
            struct.pack_into('>HH', blob, self.node - 4, 14 + each, 14)
            self.f.seek(self.offset + (i + 1) * self.node)
            self.f.write(blob)


class Window:
    """The volume's place in the image."""

    def __init__(self, f, base):
        self.f, self.base = f, base
        self.write, self.read, self.close = f.write, f.read, f.close

    def seek(self, offset):
        self.f.seek(self.base + offset)


def partition_table(f, first, last, total, name):
    """A GPT with one partition, sectors of 512 bytes."""
    entry = uuid.UUID('EBD0A0A2-B9E5-4433-87C0-68B6B72699C7').bytes_le + uuid.uuid4().bytes_le + struct.pack('<QQQ', first, last, 0) + \
        name.encode('utf-16-le').ljust(72, b'\0')
    entries = entry.ljust(128 * 128, b'\0')
    disk = uuid.uuid4().bytes_le

    def head(here, other, where):
        h = bytearray(struct.pack('<8sIIIIQQQQ16sQIII', b'EFI PART', 0x10000, 92, 0, 0, here, other, 2048, total - 34, disk, where, 128, 128,
                                  zlib.crc32(entries)))
        struct.pack_into('<I', h, 16, zlib.crc32(h))
        return bytes(h).ljust(512, b'\0')
    f.seek(512)
    f.write(head(1, total - 1, 2) + entries)
    f.seek((total - 33) * 512)
    f.write(entries + head(total - 1, 1, total - 33))


def fork(size, start, blocks):
    return struct.pack('>QIIII', size, 0, blocks, start, blocks) + bytes(56)


def collect(directory, also):
    root = Item(None, '', 0o40755, mtime=os.lstat(directory).st_mtime)
    items, inodes, where = [root], {}, {'': root}

    def add(parent, name, st, source, target=None):
        item = Item(parent, name, st.st_mode, st.st_uid, st.st_gid, st.st_mtime, 0 if stat.S_ISDIR(st.st_mode) else st.st_size, source, target)
        items.append(item)
        parent.children += 1
        if stat.S_ISDIR(st.st_mode):
            parent.folders += 1
        return item

    def walk(path, parent):
        for entry in os.scandir(directory + path):
            st = entry.stat(follow_symlinks=False)
            sub = path + '/' + entry.name
            if stat.S_ISDIR(st.st_mode):
                where[sub] = item = add(parent, entry.name, st, None)
                walk(sub, item)
            elif stat.S_ISLNK(st.st_mode):
                add(parent, entry.name, st, None, os.readlink(entry.path).encode())
            elif stat.S_ISREG(st.st_mode):
                item = add(parent, entry.name, st, entry.path)
                if st.st_nlink > 1:
                    inodes.setdefault(st.st_ino, []).append(item)
    walk('', root)
    for number, (source, paths) in enumerate(also):
        st = os.stat(source)
        for path in paths:
            parent = where['']
            sub = ''
            for part in path.strip('/').split('/')[:-1]:
                sub += '/' + part
                if sub not in where:
                    where[sub] = Item(parent, part, 0o40755, mtime=st.st_mtime)
                    items.append(where[sub])
                    parent.children += 1
                    parent.folders += 1
                parent = where[sub]
            item = Item(parent, path.rsplit('/', 1)[1], 0o100644, mtime=st.st_mtime, size=st.st_size, source=source)
            items.append(item)
            parent.children += 1
            if len(paths) > 1:
                inodes.setdefault(('also', number), []).append(item)
    return root, items, [v for v in inodes.values() if len(v) > 1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('directory')
    ap.add_argument('image')
    ap.add_argument('--size', type=int, required=True, metavar='MIB')
    ap.add_argument('--label', default='IOSROOT')
    ap.add_argument('--catalog', type=int, default=256, metavar='MIB')
    ap.add_argument('--card', action='store_true')
    ap.add_argument('--also', action='append', default=[])
    ap.add_argument('--also-dir', action='append', default=[])
    a = ap.parse_args()

    also = []
    for spec in a.also:
        source, paths = spec.split('=', 1)
        also.append((source, paths.split(',')))
    for spec in a.also_dir:
        source, paths = spec.split('=', 1)
        for name in sorted(os.listdir(source)):
            also.append((os.path.join(source, name), [p + '/' + name for p in paths.split(',')]))

    if os.path.exists(a.image):
        os.unlink(a.image)
    base = 1 << 20 if a.card else 0
    f = open(a.image, 'w+b')
    if a.card:
        whole = (a.size + 16) << 20
        f.truncate(whole)
        partition_table(f, base // 512, (base + ((a.size + 8) << 20)) // 512 - 1, whole // 512, 'ios27')
    else:
        f.truncate(a.size << 20)
    f = Window(f, base)
    with tempfile.NamedTemporaryFile(dir=os.path.dirname(os.path.abspath(a.image))) as empty:
        empty.truncate(a.size << 20)
        subprocess.run(['mkfs.hfsplus', '-s', '-J', '-b', str(BLOCK), '-c', f'c={a.catalog << 20 >> 12},a=4096', '-v', a.label, empty.name],
                       check=True, stdout=subprocess.DEVNULL)
        at = 0
        while True:                                     # what it wrote, without the holes
            try:
                at = os.lseek(empty.fileno(), at, os.SEEK_DATA)
            except OSError:
                break
            end = os.lseek(empty.fileno(), at, os.SEEK_HOLE)
            while at < end:
                piece = os.pread(empty.fileno(), min(end - at, 1 << 22), at)
                if piece.strip(b'\0'):
                    f.seek(at)
                    f.write(piece)
                at += len(piece)
    f.seek(1024)
    vh = bytearray(f.read(512))
    assert vh[:2] == b'HX' and struct.unpack_from('>I', vh, 40)[0] == BLOCK
    total, free = struct.unpack_from('>II', vh, 44)
    created = struct.unpack_from('>I', vh, 16)[0]

    def file_place(offset):
        size, _, blocks, start, count = struct.unpack_from('>QIIII', vh, offset)
        assert blocks == count, 'a special file in pieces'
        return start * BLOCK, size
    bitmap_at, bitmap_size = file_place(112)
    catalog = Tree(f, *file_place(112 + 80 * 2))

    root, items, shared = collect(a.directory, also)
    now = max(i.mtime for i in items)
    # ---- numbers and hard links ----
    root.id = ROOT
    private = Item(root, PRIVATE, 0o40000, mtime=now)
    root.children += 1
    root.folders += 1
    # the journal's two files, where mkfs put them
    info = struct.unpack_from('>I', vh, 12)[0]
    f.seek(info * BLOCK + 36)
    journal, journal_size = struct.unpack('>QQ', f.read(16))
    hidden = []
    for name, start, size in (('.journal', journal // BLOCK, journal_size), ('.journal_info_block', info, BLOCK)):
        item = Item(root, name, 0o100000, mtime=now)
        item.size, item.start, item.blocks = size, start, -(-size // BLOCK)
        root.children += 1
        hidden.append(item)
    number = 16
    for item in hidden + [private] + items[1:]:
        item.id = number
        number += 1
    inodes = []
    for links in shared:
        first = links[0]
        inode = Item(private, None, first.mode, first.uid, first.gid, first.mtime, first.size, first.source)
        inode.id = number
        inode.name = f'iNode{number}'
        number += 1
        inode.links = links
        private.children += 1
        for k, link in enumerate(links):
            link.inode, link.source, link.size = inode, None, 0
            link.prev = links[k - 1].id if k else 0
            link.next = links[k + 1].id if k + 1 < len(links) else 0
        inodes.append(inode)
    everything = items + hidden + [private] + inodes

    # ---- the files' blocks, in one piece each, behind everything mkfs put there ----
    f.seek(bitmap_at)
    bitmap = bytearray(f.read(bitmap_size))
    at = total - 1
    while not bitmap[at >> 3] & 0x80 >> (at & 7) or at >= total - 2:
        at -= 1
    at = first_block = at + 1
    files = [i for i in everything if i.size and (i.source or i.target)]
    files.sort(key=lambda i: (0 if i.source and 'dyld_shared_cache' in i.source else 1, i.id))
    for item in files:
        item.blocks = -(-item.size // BLOCK)
        item.start = at
        at += item.blocks
    if at > total - 2:
        sys.exit(f'{(at - total) * BLOCK >> 20} MiB too much for {a.size} MiB')
    f.f.flush()
    out = f.f.fileno()
    for item in files:
        if item.target is not None:
            os.pwrite(out, item.target, base + item.start * BLOCK)
            continue
        with open(item.source, 'rb') as g:
            left, offset = item.size, base + item.start * BLOCK
            while left:
                n = os.copy_file_range(g.fileno(), out, min(left, 1 << 30), None, offset)
                assert n > 0, item.source
                left -= n
                offset += n
    for b in range(first_block, at):
        if b & 7 == 0 and b + 8 <= at:
            continue
        bitmap[b >> 3] |= 0x80 >> (b & 7)
    lo, hi = -(-first_block // 8), at // 8
    if hi > lo:
        bitmap[lo:hi] = b'\xff' * (hi - lo)
    f.seek(bitmap_at)
    f.write(bitmap)

    # ---- the catalogue ----
    def key(parent, name):
        return struct.pack('>HIH', 6 + len(name), parent, len(name) // 2) + name
    records = []
    for item in everything:
        parent = item.parent.id if item.parent else ROOT_PARENT
        name = name16(item.name) if item.parent else a.label.encode('utf-16-be')
        when = item.mtime + EPOCH & 0xffffffff
        is_dir = stat.S_ISDIR(item.mode)
        flags = 0x10 if is_dir else 0x02
        birth, uid, gid, mode, special, finder, first_link, own_flags = when, item.uid, item.gid, item.mode, 0, bytes(16), 0, 0
        if item is root or item is private:
            birth = created
        if item is private:
            finder = struct.pack('>QHhhH', 0, 0x5000, 22460, 22460, 0)     # invisible, its name locked, out of sight
        if item.inode is not None:                                          # a link
            flags, birth, uid, gid, mode, special = 0x22, created, item.prev, item.next, 0o100444, item.inode.id
            finder, own_flags = b'hlnkhfs+' + struct.pack('>H', 0x100) + bytes(6), 2
        elif item.links:
            flags, special, first_link = 0x22, len(item.links), item.links[0].id
        elif item.id in (16, 17):
            finder = b'jrnlhfs+' + struct.pack('>H', 0x5000) + bytes(6)     # invisible, its name locked
        elif stat.S_ISLNK(item.mode):
            finder = b'slnkrhap' + bytes(8)
        bsd = struct.pack('>IIBBHI', uid, gid, 0, own_flags, mode, special)
        times = struct.pack('>IIIII', birth, when, when, when, 0)
        if is_dir:
            data = struct.pack('>hHII', 1, flags, item.children, item.id) + times + bsd + finder + bytes(16) + struct.pack('>II', 0, item.folders)
            assert len(data) == 88
        else:
            data = struct.pack('>hHII', 2, flags, first_link, item.id) + times + bsd + finder + bytes(16) + bytes(8) + \
                fork(item.size, item.start, item.blocks) + bytes(80)
            assert len(data) == 248
        records.append((parent, name, data))
        records.append((item.id, b'', struct.pack('>hhIH', 3 if is_dir else 4, 0, parent, len(name) // 2) + name))
    records.sort(key=lambda r: r[:2])
    for x, y in zip(records, records[1:]):
        assert x[:2] != y[:2], ('twice', y[0], y[1].decode('utf-16-be'))
    catalog.write([(key(parent, name), data) for parent, name, data in records])

    # ---- the volume's header, and its copy ----
    folders = sum(stat.S_ISDIR(i.mode) for i in everything) - 1
    struct.pack_into('>II', vh, 32, len(everything) - folders - 1, folders)
    struct.pack_into('>I', vh, 48, free - (at - first_block))
    struct.pack_into('>I', vh, 52, at)
    struct.pack_into('>I', vh, 64, number)
    for offset in (1024, (a.size << 20) - 1024):
        f.seek(offset)
        f.write(vh)
    f.close()
    print(f'{a.image}: {len(everything)} files and folders, {(at - first_block) * BLOCK >> 20} MiB of files, '
          f'{(free - (at - first_block)) * BLOCK >> 20} MiB free, catalogue {catalog.next} of {catalog.total} nodes')


if __name__ == '__main__':
    main()
