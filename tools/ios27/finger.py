#!/usr/bin/env python3
"""finger.py CARD COMMAND...    The finger and the keys of an iOS that runs in QEMU from CARD (bsd/dev/sweet_ufs.c, "semihosting-card"), in panel pixels.

  tap X Y | hold X Y MS | swipe X0 Y0 X1 Y1 MS | wait MS | key power|volup|voldown|menu [MS] | shot (power + volume up: a screenshot)   several in a row, each its own argument: "tap 360 800" "wait 500"

CARD.input must be there (empty) before QEMU starts: "new" makes it. X, Y count from the top left of the 720x1604 panel.
"""
import struct
import sys

card, *commands = sys.argv[1:]
if commands == ['new']:
    open(card + '.input', 'wb').close()
    sys.exit()
out = []


def finger(down, x, y, ms):
    out.append(struct.pack('<6I', 1, 0, down, int(x), int(y), int(ms)))


for c in commands:
    what, *v = c.split()
    if what == 'tap':
        finger(1, v[0], v[1], 90)
        finger(0, v[0], v[1], 30)
    elif what == 'hold':
        for _ in range(int(v[2]) // 50):
            finger(1, v[0], v[1], 50)
        finger(0, v[0], v[1], 30)
    elif what == 'swipe':
        x0, y0, x1, y1, ms = map(int, v)
        steps = max(ms // 16, 2)
        for i in range(steps + 1):
            finger(1, x0 + (x1 - x0) * i // steps, y0 + (y1 - y0) * i // steps, 16)
        finger(0, x1, y1, 30)
    elif what == 'wait':
        ms = int(v[0])
        while ms > 0:
            out.append(struct.pack('<6I', 0, 0, 0, 0, 0, min(ms, 10000)))
            ms -= 10000
    elif what == 'key':
        k = ('power', 'volup', 'voldown', 'menu').index(v[0])
        out += [struct.pack('<6I', 2, k, 1, 0, 0, int(v[1]) if len(v) > 1 else 120), struct.pack('<6I', 2, k, 0, 0, 0, 50)]
    elif what == 'shot':
        for k, down, ms in ((0, 1, 60), (1, 1, 150), (1, 0, 60), (0, 0, 50)):
            out.append(struct.pack('<6I', 2, k, down, 0, 0, ms))
    else:
        sys.exit(f'{c}?\n{__doc__}')
with open(card + '.input', 'ab') as f:
    f.write(b''.join(out))
