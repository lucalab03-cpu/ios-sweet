"""extraram.py IN.adt OUT.adt BASE:END...: a device tree with /chosen "hakios-extra-ram", RAM beside the kernel's window (Scion's patch 1512 in the fork,
osfmk/arm64/arm_vm_init.c; boot-arg extra_ram=0 leaves it out). The Moto G05: phone.py's LAMU_RAM."""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import adt

# The free RAM below the kernel's window (0x140000000 + 4 GB - 2 MB) on this phone, from its own /proc/iomem and reserved-memory (lamu-info: proc-iomem.txt,
# live.dts): above 4 GB nothing is reserved but the memory controller's page at 0x13ffff000 (dramc-rk0), which stays 2 MB away.
LAMU_RAM = ((0x100000000, 0x13fe00000),)


def add(root, ranges):
    chosen = next(c for c in root.children if c.name == 'chosen')
    base = struct.unpack('<Q', next(v for k, _, v in chosen.props if k == 'dram-base'))[0]
    for a, b in ranges:
        assert a % 0x4000 == 0 and b % 0x4000 == 0 and a < b <= base, (hex(a), hex(b), hex(base))
    chosen.props = [p for p in chosen.props if p[0] != 'hakios-extra-ram']
    chosen.props.append(('hakios-extra-ram', 0, b''.join(struct.pack('<QQ', a, b - a) for a, b in ranges)))


if __name__ == '__main__':
    root, _ = adt.parse(open(sys.argv[1], 'rb').read())
    add(root, [tuple(int(x, 16) for x in r.split(':')) for r in sys.argv[3:]] or LAMU_RAM)
    open(sys.argv[2], 'wb').write(adt.serialize(root))
