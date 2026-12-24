#!/usr/bin/env python3
"""Room for the list of runs in a payload whose root is a file of Android's (tools/iosfile, bsd/dev/sweet_ufs.c "struct sweet_map").

  payload-map.py KERNEL OLD_PAYLOAD OUT [--runs 4096]

OUT is OLD_PAYLOAD with KERNEL and with /sweet-ufs "map" in its device tree, all zeros. On the phone, before every start, `iosfile put FILE
OUT` writes the list there. Until it does the kernel refuses the root: it never takes the whole partition by mistake.
"""
import argparse
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import adt  # noqa: E402
import mkpayload  # noqa: E402
import repayload  # noqa: E402

HEAD, RUN = 48, 8

ap = argparse.ArgumentParser()
ap.add_argument('kernel')
ap.add_argument('old')
ap.add_argument('out')
ap.add_argument('--runs', type=int, default=4096)
a = ap.parse_args()
assert 1 <= a.runs <= 4096, 'SWEET_MAP_MAX is 4096'

_, blob, cmdline = repayload.read_payload(a.old)
root, _ = adt.parse(blob)
ufs = [n for n in root.children if n.name == 'sweet-ufs']
assert len(ufs) == 1, 'no /sweet-ufs in the device tree'
size = HEAD + RUN * a.runs
if ufs[0].prop('map') is None:
    ufs[0].props.append(('map', 0, bytes(size)))
else:
    sys.exit(f'{a.old}: already has a map')
with tempfile.NamedTemporaryFile(suffix='.adt') as f:
    f.write(adt.serialize(root))
    f.flush()
    out, info = mkpayload.build(a.kernel, f.name, cmdline)
open(a.out, 'wb').write(out)
print(f'{a.out}: {len(out)} bytes, room for {a.runs} runs, boot-args {len(cmdline)} characters')
