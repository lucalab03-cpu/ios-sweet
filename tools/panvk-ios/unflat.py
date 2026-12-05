#!/usr/bin/env python3
"""
unflat.py DYLIB [OUT] [--resign] [--check-only]

metal16 (fetchult65): loading libvulkan_panfrost.dylib took 1.8 s (backboardd) to 5.4 s (PosterBoard) of CPU on the
loading thread, with almost no page faults or page-ins: dyld's own work. Mesa declares every driver entrypoint as a weak
symbol and the iOS link leaves the ones nobody defines to load time (-undefined dynamic_lookup): 7435 pointers of the
dispatch tables (__DATA_CONST __const) bound "flat-namespace" (weak_import). dyld looks each one up in every image of
the process, finds none (no image on iOS defines _panvk_*, _panvk_vN_*, _vk_common_*, _vk_cmd_enqueue_*, _wsi_*), and
writes NULL. The more images a process has, the longer it takes (PosterBoard, Settings, Messages: the slowest).

This removes those binds from the bind opcodes (LC_DYLD_INFO_ONLY), so the pointers stay what the file holds, NULL: the
same tables as before, without the lookups. Only flat-namespace weak imports whose names are Vulkan entrypoints go
(the regex below, the one panvk-ios.yml checks); every other bind is written again unchanged. The stream gets shorter
and is padded with BIND_OPCODE_DONE, so no offset in the file moves.

--resign: recompute the page hashes of the ad-hoc signature (every CodeDirectory) in place, for a file already signed
(in CI, `codesign -s - --force` after this does the same). The hashes of the unchanged file are checked first.
"""
import hashlib
import re
import struct
import sys

ENTRY = re.compile(rb'^_(panvk|panvk_v[0-9]+|vk_common|vk_cmd_enqueue|vk_cmd_enqueue_unless_primary|wsi)_[A-Z][A-Za-z0-9]*$')

LC_SEGMENT_64 = 0x19
LC_DYLD_INFO = 0x22
LC_DYLD_INFO_ONLY = 0x80000022
LC_CODE_SIGNATURE = 0x1d
LC_DYLD_CHAINED_FIXUPS = 0x80000034


def uleb(b, i):
    v = s = 0
    while True:
        x = b[i]
        i += 1
        v |= (x & 0x7f) << s
        s += 7
        if not x & 0x80:
            return v, i


def sleb(b, i):
    v = s = 0
    while True:
        x = b[i]
        i += 1
        v |= (x & 0x7f) << s
        s += 7
        if not x & 0x80:
            if x & 0x40:
                v -= 1 << s
            return v, i


def enc_uleb(v):
    out = bytearray()
    while True:
        x = v & 0x7f
        v >>= 7
        out.append(x | (0x80 if v else 0))
        if not v:
            return bytes(out)


def enc_sleb(v):
    out = bytearray()
    while True:
        x = v & 0x7f
        v >>= 7
        done = (v == 0 and not x & 0x40) or (v == -1 and x & 0x40)
        out.append(x | (0 if done else 0x80))
        if done:
            return bytes(out)


def parse(d):
    magic, cpu, sub, ftype, ncmds, sizeofcmds, flags, _ = struct.unpack_from('<IiiIIIII', d, 0)
    assert magic == 0xfeedfacf, 'not a thin 64-bit Mach-O'
    segs, info, sig = [], None, None
    off = 32
    for _ in range(ncmds):
        cmd, size = struct.unpack_from('<II', d, off)
        if cmd == LC_SEGMENT_64:
            name = d[off + 8:off + 24].rstrip(b'\0').decode()
            vmaddr, vmsize, fileoff, filesize = struct.unpack_from('<QQQQ', d, off + 24)
            segs.append((name, vmaddr, vmsize, fileoff, filesize))
        elif cmd in (LC_DYLD_INFO, LC_DYLD_INFO_ONLY):
            info = (off,) + struct.unpack_from('<10I', d, off + 8)
        elif cmd == LC_CODE_SIGNATURE:
            sig = struct.unpack_from('<II', d, off + 8)
        elif cmd == LC_DYLD_CHAINED_FIXUPS:
            raise SystemExit('chained fixups: nothing for this tool (binds are not opcodes)')
        off += size
    assert info, 'no LC_DYLD_INFO(_ONLY)'
    return segs, info, sig


def decode_binds(b):
    """Every bind of a non-lazy bind stream, with its whole state."""
    out = []
    i, ordinal, name, flags, typ, addend, seg, addr = 0, 0, b'', 0, 1, 0, 0, 0
    while i < len(b):
        x = b[i]
        i += 1
        op, imm = x & 0xf0, x & 0x0f
        if op == 0x00:
            break
        elif op == 0x10:
            ordinal = imm
        elif op == 0x20:
            ordinal, i = uleb(b, i)
        elif op == 0x30:
            ordinal = (imm | ~0x0f) if imm else 0
        elif op == 0x40:
            flags = imm
            e = b.index(b'\0', i)
            name = bytes(b[i:e])
            i = e + 1
        elif op == 0x50:
            typ = imm
        elif op == 0x60:
            addend, i = sleb(b, i)
        elif op == 0x70:
            seg = imm
            addr, i = uleb(b, i)
        elif op == 0x80:
            v, i = uleb(b, i)
            addr = (addr + v) & 0xffffffffffffffff
        elif op == 0x90:
            out.append((ordinal, name, flags, typ, addend, seg, addr))
            addr += 8
        elif op == 0xa0:
            out.append((ordinal, name, flags, typ, addend, seg, addr))
            v, i = uleb(b, i)
            addr = (addr + v + 8) & 0xffffffffffffffff
        elif op == 0xb0:
            out.append((ordinal, name, flags, typ, addend, seg, addr))
            addr += imm * 8 + 8
        elif op == 0xc0:
            n, i = uleb(b, i)
            skip, i = uleb(b, i)
            for _ in range(n):
                out.append((ordinal, name, flags, typ, addend, seg, addr))
                addr += skip + 8
        else:
            raise SystemExit('bind opcode 0x%02x not handled (threaded binds?)' % x)
    return out


def encode_binds(recs):
    out = bytearray()
    st = [None, None, None, None, None, None]
    for ordinal, name, flags, typ, addend, seg, addr in recs:
        if ordinal != st[0]:
            if ordinal <= 0:
                out.append(0x30 | (ordinal & 0x0f))
            elif ordinal < 16:
                out.append(0x10 | ordinal)
            else:
                out += b'\x20' + enc_uleb(ordinal)
            st[0] = ordinal
        if (name, flags) != (st[1], st[2]):
            out.append(0x40 | flags)
            out += name + b'\0'
            st[1], st[2] = name, flags
        if typ != st[3]:
            out.append(0x50 | typ)
            st[3] = typ
        if addend != st[4]:
            out += b'\x60' + enc_sleb(addend)
            st[4] = addend
        out.append(0x70 | seg)
        out += enc_uleb(addr)
        out.append(0x90)
    out.append(0x00)
    return bytes(out)


def code_directories(d, sig):
    dataoff, datasize = sig
    magic, length, count = struct.unpack_from('>III', d, dataoff)
    assert magic == 0xfade0cc0, 'no embedded signature'
    for k in range(count):
        typ, off = struct.unpack_from('>II', d, dataoff + 12 + 8 * k)
        base = dataoff + off
        if struct.unpack_from('>I', d, base)[0] == 0xfade0c02:
            yield base


def rehash(d, sig, write):
    """Check (write=False) or rewrite (write=True) every CodeDirectory's code page hashes; returns pages differing."""
    algos = {1: 'sha1', 2: 'sha256', 3: 'sha256', 4: 'sha384'}
    differing = 0
    for cd in code_directories(d, sig):
        (magic, length, version, flags, hashOffset, identOffset, nSpecial, nCode, codeLimit, hashSize, hashType,
         platform, pageSize) = struct.unpack_from('>IIIIIIIIIBBBB', d, cd)
        page = 1 << pageSize
        for n in range(nCode):
            start = n * page
            h = hashlib.new(algos[hashType], d[start:min(start + page, codeLimit)]).digest()[:hashSize]
            at = cd + hashOffset + n * hashSize
            if d[at:at + hashSize] != h:
                differing += 1
                if write:
                    d[at:at + hashSize] = h
    return differing


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    resign, check_only = '--resign' in sys.argv, '--check-only' in sys.argv
    src = args[0]
    dst = args[1] if len(args) > 1 else src
    d = bytearray(open(src, 'rb').read())
    segs, info, sig = parse(d)
    cmdoff, rebase_off, rebase_size, bind_off, bind_size = info[:5]
    if resign:
        assert sig, 'no signature to rehash'
        bad = rehash(d, sig, write=False)
        assert bad == 0, '%d page hashes of the input do not match: not rehashing an unknown signature' % bad
    stream = bytes(d[bind_off:bind_off + bind_size])
    recs = decode_binds(stream)
    gone = [r for r in recs if r[0] == -2 and r[2] & 1 and ENTRY.match(r[1])]
    kept = [r for r in recs if not (r[0] == -2 and r[2] & 1 and ENTRY.match(r[1]))]
    flat_other = [r for r in kept if r[0] == -2]
    print('%s: %d binds: %d flat-namespace weak entrypoint lookups removed, %d kept (%d other flat lookups)'
          % (src, len(recs), len(gone), len(kept), len(flat_other)))
    for r in flat_other[:20]:
        print('  kept flat lookup: %s' % r[1].decode())
    if check_only:
        return
    if not gone:
        print('nothing to do')
        if dst != src:
            open(dst, 'wb').write(d)
        return
    # the pointers dyld would have set to NULL: what the file holds there must already be 0 (addend 0)
    nonzero = 0
    for ordinal, name, flags, typ, addend, seg, addr in gone:
        assert typ == 1 and addend == 0, (name, typ, addend)
        sname, vmaddr, vmsize, fileoff, filesize = segs[seg]
        at = fileoff + addr
        assert addr + 8 <= filesize, (name, sname, hex(addr))
        if d[at:at + 8] != b'\0' * 8:
            nonzero += 1
            d[at:at + 8] = b'\0' * 8
    new = encode_binds(kept)
    assert len(new) <= bind_size, 'the new bind stream is longer (%d > %d)' % (len(new), bind_size)
    assert decode_binds(new) == kept, 'round trip of the kept binds failed'
    d[bind_off:bind_off + bind_size] = new + b'\0' * (bind_size - len(new))
    print('bind stream %d -> %d bytes (padded with DONE to %d); %d table slots were not 0 in the file (set to 0)'
          % (bind_size, len(new), bind_size, nonzero))
    if resign:
        print('signature: %d page hashes rewritten' % rehash(d, sig, write=True))
        assert rehash(d, sig, write=False) == 0
    open(dst, 'wb').write(d)


if __name__ == '__main__':
    main()
