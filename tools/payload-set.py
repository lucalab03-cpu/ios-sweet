#!/usr/bin/env python3
"""Change a built payload in place of rebuilding it: same kernel, other boot-args or ADT numbers.

  payload-set.py OLD_PAYLOAD OUT [--set NAME=VALUE ...] [--unset NAME ...] [--adt-u32 /PATH:PROP=VALUE ...]

--set adds a boot-arg or changes its value, --unset removes it; --adt-u32 changes a 4-byte ADT property that is
already there (e.g. --adt-u32 /arm-io/disp0:canvas-width=720). The ADT keeps its size, so the payload's layout
(mkpayload.py's header) does not move. Every change is printed and read back. Needs adt.py next to this file.
"""
import argparse, hashlib, os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt  # noqa: E402

CMDLINE_OFF, CMDLINE_LEN = 0x48, 608


def find(node, path):
    for part in [p for p in path.split('/') if p]:
        node = next((c for c in node.children if c.name == part), None)
        if node is None:
            sys.exit(f'payload-set: no ADT node {path}')
    return node


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('old')
    ap.add_argument('out')
    ap.add_argument('--set', action='append', default=[], metavar='NAME=VALUE')
    ap.add_argument('--unset', action='append', default=[], metavar='NAME')
    ap.add_argument('--adt-u32', action='append', default=[], metavar='/PATH:PROP=VALUE')
    a = ap.parse_args()

    blob = bytearray(open(a.old, 'rb').read())
    if blob[:8] != b'SWEETXNU':
        sys.exit('payload-set: not a SWEETXNU payload')

    args = blob[CMDLINE_OFF:CMDLINE_OFF + CMDLINE_LEN].split(b'\0')[0].decode().split()
    for item in a.set:
        name = item.split('=', 1)[0]
        args = [x for x in args if x.split('=', 1)[0] != name] + [item]
    for name in a.unset:
        args = [x for x in args if x.split('=', 1)[0] != name]
    line = ' '.join(args).encode()
    if len(line) >= CMDLINE_LEN:
        sys.exit(f'payload-set: boot-args {len(line)} bytes, at most {CMDLINE_LEN - 1}')
    blob[CMDLINE_OFF:CMDLINE_OFF + CMDLINE_LEN] = line.ljust(CMDLINE_LEN, b'\0')

    adt_off, adt_size = struct.unpack_from('<2Q', blob, 0x20)
    root, _ = adt.parse(bytes(blob[adt_off:adt_off + adt_size]))
    for item in a.adt_u32:
        where, value = item.rsplit('=', 1)
        path, prop = where.rsplit(':', 1)
        node = find(root, path)
        for i, (n, flags, v) in enumerate(node.props):
            if n == prop:
                if len(v) != 4:
                    sys.exit(f'payload-set: {path}:{prop} is {len(v)} bytes, not 4')
                node.props[i] = (n, flags, struct.pack('<I', int(value, 0)))
                print(f'  ADT {path}:{prop} {int.from_bytes(v, "little")} -> {int(value, 0)}')
                break
        else:
            sys.exit(f'payload-set: no property {prop} in {path}')
    new_adt = adt.serialize(root)
    if len(new_adt) != adt_size:
        sys.exit('payload-set: the ADT changed size')
    blob[adt_off:adt_off + adt_size] = new_adt

    open(a.out, 'wb').write(blob)
    print(f'{a.out}: {len(blob)} bytes, sha256 {hashlib.sha256(blob).hexdigest()}')
    print(f'  boot-args ({len(line)} bytes): {line.decode()}')


if __name__ == '__main__':
    main()
