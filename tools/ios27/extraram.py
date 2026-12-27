"""extraram.py IN.adt OUT.adt [BASE:END...]: a device tree with /chosen "hakios-extra-ram", RAM beside the kernel's window (Scion's patch 1512 in the fork,
osfmk/arm64/arm_vm_init.c; boot-arg extra_ram=0 leaves it out); without ranges the Moto G05's, as phone.py gives it, and /chosen "sweet-ram-watch" (0239:
bsd/dev/lamu_top.c looks whether something outside the kernel writes there; sweetramwatch=0)."""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import adt

# The free RAM below the kernel's window (0x140000000 + 4 GB - 2 MB) on this phone, from its own /proc/iomem and reserved-memory (lamu-info: proc-iomem.txt,
# live.dts): above 4 GB nothing is reserved but the memory controller's page at 0x13ffff000 (dramc-rk0), which stays 2 MB away.
LAMU_RAM = ((0x100000000, 0x13fe00000),)
# Free as well, but below 4 GB: a device that takes only 32-bit addresses and was left running by Android could write there. Watched first.
LAMU_WATCH = ((0xc0200000, 0x100000000),)


def add(root, ranges, watched=()):
    chosen = next(c for c in root.children if c.name == 'chosen')
    base = struct.unpack('<Q', next(v for k, _, v in chosen.props if k == 'dram-base'))[0]
    for a, b in (*ranges, *watched):
        assert a % 0x4000 == 0 and b % 0x4000 == 0 and a < b <= base, (hex(a), hex(b), hex(base))
    for name, what in (('hakios-extra-ram', ranges), ('sweet-ram-watch', watched)):
        chosen.props = [p for p in chosen.props if p[0] != name]
        if what:
            chosen.props.append((name, 0, b''.join(struct.pack('<QQ', a, b - a) for a, b in what)))


if __name__ == '__main__':
    root, _ = adt.parse(open(sys.argv[1], 'rb').read())
    if sys.argv[3:]:
        add(root, [tuple(int(x, 16) for x in r.split(':')) for r in sys.argv[3:]])
    else:
        add(root, LAMU_RAM, LAMU_WATCH)
    open(sys.argv[2], 'wb').write(adt.serialize(root))
