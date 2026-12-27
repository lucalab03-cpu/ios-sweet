"""phone.py PAYLOAD KERNEL OUT map|nomap ARGS...: a payload that starts iOS 27 on the Moto G05: KERNEL with ARGS and the device tree of PAYLOAD (an earlier one),
its canvas at sweetfb_w x sweetfb_h. map: with the room for the runs of iOS's volume (`iosfile put` fills it); nomap: none, for a start without a system.
With connsys_step= among ARGS it gets the "wlan" node, without which launchd does not start iOS's Wi-Fi program (com.apple.wifid: _LimitLoadToDeviceTree;
scion-kernel, docs/ios27/WIFI.md); the kernel writes the radio's address there. The RAM below the kernel's window goes in too (extraram.py)."""
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)
import adt
import extraram
import repayload


def kid(node, name):
    return next(c for c in node.children if c.name == name)


def main():
    old, kernel, out, room, *args = sys.argv[1:]
    assert room in ('map', 'nomap'), __doc__
    root, _ = adt.parse(repayload.read_payload(old)[1])
    said = dict(a.split('=', 1) for a in args if '=' in a)
    volume = kid(root, 'sweet-ufs')
    if room == 'nomap':
        volume.props = [p for p in volume.props if p[0] != 'map']
    else:
        assert any(p[0] == 'map' for p in volume.props), 'no room for the runs in %s' % old
    canvas = {'canvas-width': int(said['sweetfb_w']), 'canvas-height': int(said['sweetfb_h'])}
    io = kid(root, 'arm-io')
    screen = kid(io, 'disp0')
    screen.props = [(k, f, struct.pack('<I', canvas[k]) if k in canvas else v) for k, f, v in screen.props]
    io.children = [c for c in io.children if c.name != 'wlan']
    if 'connsys_step' in said:
        node = adt.Node()
        node.props = [('name', 0, b'wlan\0'), ('device_type', 0, b'wlan\0'), ('compatible', 0, b'wlan,mt6631\0'),
                      ('local-mac-address', 0, next(v for k, _, v in kid(root, 'chosen').props if k == 'mac-address-wifi0'))]
        io.children.append(node)
    extraram.add(root, extraram.LAMU_RAM, extraram.LAMU_WATCH)
    with tempfile.NamedTemporaryFile() as tree:
        tree.write(adt.serialize(root))
        tree.flush()
        sys.exit(subprocess.call([sys.executable, os.path.join(os.path.dirname(HERE), 'mkpayload.py'), kernel, tree.name, out, '--cmdline', ' '.join(args)]))


main()
