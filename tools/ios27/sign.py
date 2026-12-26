#!/usr/bin/env python3
"""sign.py PROGRAM ENTITLEMENTS.plist IDENTIFIER    Signs an arm64 program that the linker left ad-hoc signed again, ad hoc and with entitlements, as ldid does it.

For test programs that were linked on Linux (tools/air/linux/sdk.sh's cc -Wl,-adhoc_codesign)."""
import hashlib
import plistlib
import struct
import sys

PAGE, SPECIAL = 4096, 7
CODE_DIRECTORY, REQUIREMENTS, ENTITLEMENTS, DER, SUPERBLOB = 0xfade0c02, 0xfade0c01, 0xfade7171, 0xfade7172, 0xfade0cc0


def commands(d):
    at = 32
    for _ in range(struct.unpack_from('<I', d, 16)[0]):
        command, size = struct.unpack_from('<2I', d, at)
        yield at, command
        at += size


def der(tag, body):
    n = len(body)
    head = bytes([n]) if n < 128 else bytes([0x80 | (n.bit_length() + 7) // 8]) + n.to_bytes((n.bit_length() + 7) // 8, 'big')
    return bytes([tag]) + head + body


def value(v):
    if isinstance(v, bool):
        return der(1, b'\xff' if v else b'\0')
    if isinstance(v, int):
        return der(2, v.to_bytes(v.bit_length() // 8 + 1, 'big', signed=True))
    if isinstance(v, str):
        return der(12, v.encode())
    if isinstance(v, list):
        return der(0x30, b''.join(map(value, v)))
    if isinstance(v, dict):
        return der(0xb0, b''.join(der(0x30, value(k) + value(v[k])) for k in sorted(v)))
    sys.exit(f'{type(v)} in the entitlements')


def blob(magic, body):
    return struct.pack('>2I', magic, 8 + len(body)) + body


def main():
    name, wanted, identifier = sys.argv[1:]
    old = open(name, 'rb').read()
    with open(wanted, 'rb') as f:
        entitlements = plistlib.load(f)
    if struct.unpack_from('<2I', old) != (0xfeedfacf, 0x100000c):
        sys.exit('not an arm64 program')
    where = {command: at for at, command in commands(old) if command == 0x1d}
    if not where:
        sys.exit('not signed by the linker (-Wl,-adhoc_codesign)')
    limit = struct.unpack_from('<I', old, where[0x1d] + 8)[0]
    text = next(struct.unpack_from('<4Q', old, at + 24)[3] for at, command in commands(old) if command == 0x19 and old[at + 8:at + 15] == b'__TEXT\0')
    others = {2: blob(REQUIREMENTS, bytes(4)), 5: blob(ENTITLEMENTS, plistlib.dumps(entitlements)),
              7: blob(DER, der(0x70, value(1) + value(entitlements)))}
    identifier = identifier.encode() + b'\0'

    def signature(d):
        special = [hashlib.sha256(others[slot]).digest() if slot in others else bytes(32) for slot in range(SPECIAL, 0, -1)]
        pages = [hashlib.sha256(d[at:min(at + PAGE, limit)]).digest() for at in range(0, limit, PAGE)]
        first = 88 + len(identifier) + 32 * SPECIAL
        head = struct.pack('>9I4BI', CODE_DIRECTORY, first + 32 * len(pages), 0x20400, 2, first, 88, SPECIAL, len(pages), limit, 32, 2, 0, 12, 0)
        head += bytes(12) + struct.pack('>4Q', 0, 0, text, 1)       # the text segment; 1: a main program
        parts = [(0, head + identifier + b''.join(special + pages)), *others.items()]
        at, index = 12 + 8 * len(parts), b''
        for slot, body in parts:
            index += struct.pack('>2I', slot, at)
            at += len(body)
        return struct.pack('>3I', SUPERBLOB, at, len(parts)) + index + b''.join(body for _, body in parts)

    size = (len(signature(old)) + 15) & ~15
    new = bytearray(old[:limit])
    struct.pack_into('<I', new, where[0x1d] + 12, size)
    for at, command in commands(old):
        if command == 0x19 and old[at + 8:at + 18] == b'__LINKEDIT':
            _, _, start, _ = struct.unpack_from('<4Q', old, at + 24)
            struct.pack_into('<Q', new, at + 32, limit + size - start + 0x3fff & ~0x3fff)
            struct.pack_into('<Q', new, at + 48, limit + size - start)
    with open(name, 'r+b') as f:
        f.write(new + signature(new).ljust(size, b'\0'))
        f.truncate()
    print(f'{name}: {size} bytes of signature, {len(entitlements)} entitlements')


main()
