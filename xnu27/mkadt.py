#!/usr/bin/env python3
"""The device tree of the Moto G05 for iOS 27: the one of a payload that boots iOS 16, as an iPhone 11 (iPhone12,1, N104AP).

  mkadt.py OLD_PAYLOAD N104_DEVICETREE OUT [--qemu] [--map RUNS]

N104_DEVICETREE is Firmware/all_flash/DeviceTree.n104ap.im4p of iOS 27's restore image (Apple's: not in this repository); its /product
says what iOS asks MobileGestalt about, as the iPhone X's does for iOS 16. After scion-kernel's tools/ios27/mkadt_starlte.py --iphone11.
--map: room for the list of a root in a file (tools/iosfile). --qemu: QEMU's virt board instead of the phone (no storage, no panel),
with the phone's 13 MHz counter: qemu-sweet.py --cpu cortex-a55,cntfrq=13000000.
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import adt  # noqa: E402
import repayload  # noqa: E402

# what mkadt.py leaves out of the donor's /product: values iBoot fills in from the phone's own store, empty here
SKIP = ('name', 'AAPL,phandle')


def cstr(s):
    return s.encode() + b'\0'


def u32(v):
    return struct.pack('<I', v)


def u64(*v):
    return struct.pack('<%dQ' % len(v), *v)


def child(node, name):
    found = [c for c in node.children if c.name == name]
    assert len(found) == 1, f'{len(found)} nodes "{name}"'
    return found[0]


def put(node, name, value):
    for i, (key, flags, _) in enumerate(node.props):
        if key == name:
            node.props[i] = (key, 0, value)
            return
    node.props.append((name, 0, value))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('old')
    ap.add_argument('donor')
    ap.add_argument('out')
    ap.add_argument('--qemu', action='store_true')
    ap.add_argument('--cpus', type=int, default=1, help='with --qemu: how many cores (qemu-sweet.py --cpus)')
    ap.add_argument('--card', metavar='FILE', help='with --qemu: the card is this file of the computer (whole path; it has a GPT with the partition of ufsroot=)')
    ap.add_argument('--log-screen', action='store_true', help='with --qemu: a console of 400 lines of 100 letters at 0x90000000 (qemu-sweet.py --fb 0x90000000,1600,12800)')
    ap.add_argument('--map', type=int, default=0, metavar='RUNS')
    a = ap.parse_args()

    root, _ = adt.parse(repayload.read_payload(a.old)[1])
    donor, _ = adt.parse(adt.load(a.donor))
    assert donor.prop('model').rstrip(b'\0') == b'iPhone12,1', donor.prop('model')

    put(root, 'compatible', cstr('N104AP') + cstr('iPhone12,1') + cstr('xiaomi,sweet') + cstr('motorola,lamu') + cstr('mediatek,mt6768') + cstr('AppleARM'))
    put(root, 'model', cstr('iPhone12,1'))
    put(root, 'target-type', cstr('N104'))
    put(root, 'target-sub-type', cstr('N104AP'))
    name = donor.prop('platform-name')      # MobileGestalt's HardwarePlatform; without it PosterBoard ends
    put(root, 'platform-name', name if name and name.strip(b'\0') else cstr('t8030'))

    chosen = child(root, 'chosen')
    put(chosen, 'random-seed', os.urandom(256))     # xnu-12377 wants 256 bytes
    put(chosen, 'display-scale', u32(2))
    put(chosen, 'chip-id', u32(0x8030))

    product = child(root, 'product')
    keep = [p for p in product.props if p[0] in SKIP]
    new = [(k, 0, v) for k, f, v in child(donor, 'product').props if k not in SKIP and not f]
    product.props = keep + new
    product.children = []
    put(product, 'artwork-device-subtype', u32(1792))
    put(product, 'artwork-scale-factor', u32(2))
    disp = child(child(root, 'arm-io'), 'disp0')
    # the panel is 720x1604: the iPhone 11's width in points is 414 (828 pixels), its height is taken in the panel's shape
    put(disp, 'canvas-width', u32(828))
    put(disp, 'canvas-height', u32(1844))

    cpus = child(root, 'cpus')
    for i, c in enumerate(cpus.children):
        big = i >= 6
        put(c, 'compatible', cstr('arm,cortex-a75' if big else 'arm,cortex-a55') + cstr('qcom,kryo470') + cstr('ARM,v8'))
    if a.map:
        put(child(root, 'sweet-ufs'), 'map', bytes(48 + 8 * a.map))
    if a.qemu:
        cpus.children = cpus.children[:a.cpus]
        for i, c in enumerate(cpus.children):
            put(c, 'reg', u32(i))                # QEMU numbers its cores in MPIDR's Aff0, the phone in Aff1
        if a.card:
            put(child(root, 'sweet-ufs'), 'semihosting-card', cstr(os.path.abspath(a.card)))
        else:
            root.children = [c for c in root.children if c.name != 'sweet-ufs']
        io = child(root, 'arm-io')
        base = struct.unpack_from('<Q', io.prop('ranges'), 8)[0]        # the children's addresses count from here
        put(child(io, 'gic'), 'reg', u64(0x08000000 - base, 0x10000, 0x080a0000 - base, 0xf60000))
        put(chosen, 'dram-base', u64(0xb0000000))
        put(chosen, 'dram-size', u64(0x80000000))
        if a.log_screen:
            fb = child(root, 'sweet-fbcon')
            for key, value in (('reg', u64(0x90000000, 1600 * 4 * 12800)), ('width', u32(1600)), ('height', u32(12800)), ('stride', u32(1600 * 4))):
                put(fb, key, value)
        put(child(root, 'pram'), 'reg', u64(0x9e000000, 0x100000))
    blob = adt.serialize(root)
    open(a.out, 'wb').write(blob)
    print(f'{a.out}: {len(blob)} bytes, /product has {len(new)} of the iPhone 11\'s properties')


if __name__ == '__main__':
    main()
