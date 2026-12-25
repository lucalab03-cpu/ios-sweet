#!/bin/bash
# install.sh ROOT FRONTEND DYLIB     Metal for iOS 27 on the G05, into the directory stage.py made (as root).
# FRONTEND = frontend-mac.sh's stage directory (metal27's artifact), DYLIB = mali-dylib.sh's libmali_metal.dylib.
# TEST="mtl27test mtltest3d mmcheck": these test programs run once at every start (/private/var/tmp/sweet-*.log). mmcheck: the driver's own
# 26 tests, once for each mmtest (malitest-mm.log there), fifteen minutes after the start. mmtest and mmcheck are taken from beside the DYLIB.
# Then CoreAnimation by the GPU: CA_SOFTWARE=0 python3 tune.py ROOT. After scion-kernel's steps.d/80, 82 and 83 (MIT-0).
#
# /private/var/local holds what a process reads when it opens its device (all of it can be changed on the phone):
#   mtl2-clients           who gets a Metal device; mtl2-native: who gets this driver (there is no other one here)
#   mtl2-native-stay       who stays on it after a refusal: everybody, for the same reason
#   mtl2-env               KEY=VALUE lines for the environment
#   mtl2.log, m2v-cache    the log; the compiled shaders, by user
set -euo pipefail
R=${1:?usage: install.sh ROOT FRONTEND DYLIB} F=${2:?} D=${3:?}
B=$R/System/Library/Extensions/SweetMTLDriver.bundle L=$R/private/var/local
rm -rf "$B"
mkdir -p "$B" "$L" "$R/usr/local/bin" "$R/usr/local/share/sweet"
install -m 755 "$F/SweetMTLDriver.bundle/SweetMTLDriver" "$D" "$B/"
install -m 644 "$F/SweetMTLDriver.bundle/Info.plist" "$B/"
[ "$(basename "$D")" = libmali_metal.dylib ]
install -m 755 "$F/mtl27test" "$F/mtltest3d" "$R/usr/local/bin/"
install -m 644 "$F/mtltest3d.metallib" "$R/usr/local/share/sweet/"
install -m 755 "$(dirname "$D")/mmtest" "$(dirname "$D")/mmcheck" "$R/usr/local/bin/"
for f in mtl2-clients mtl2-native mtl2-native-stay; do echo '*' > "$L/$f"; done
cat > "$L/mtl2-env" <<'ENV'
SWEET_MTL2_DEXR=1
SWEET_MTL2_FLUSH=2
SWEET_MTL2_KERNEL_LIBS=*
SWEET_MTL2_COMPILE_POLICY=1
SWEET_MTL2_CALLBACK_POOL=1
SWEET_MTL2_SURFACE_SWEEP=1
HOT_MTL2_CONSOLE=1
MM_LAZY_HEAP=1
MM_IDLE_HEAP=1
MM_MSAA=1
MM_DEPTH=1
MM_VISIBLE=1
MM_AFBC=0
MM_WATCHDOG_S=30
ENV
chmod 644 "$L"/mtl2-*
: > "$L/mtl2.log"
chmod 666 "$L/mtl2.log"
mkdir -p "$L/m2v-cache" "$L/mtl2-native-refused"
chmod 777 "$L/m2v-cache" "$L/mtl2-native-refused"
chown 501:501 "$L/mtl2-native-refused"
TEST=${TEST:-} python3 - "$R/System/Library/xpc/launchd.plist" <<'PY'
import os, plistlib, sys
with open(sys.argv[1], 'rb') as f:
    d = plistlib.load(f)
jobs = d['LaunchDaemons']
for name, program in (('mtl27test', ['/usr/local/bin/mtl27test', '--delay', '60']), ('mtltest3d', ['/usr/local/bin/mtltest3d']),
                      ('mmcheck', ['/usr/local/bin/mmcheck', '--after', '900', '--once', '/private/var/local/mmcheck.done',
                                   '/usr/local/bin/mmtest', '/private/var/tmp/malitest-mm.log'])):
    key = '/System/Library/LaunchDaemons/sweet.%s.plist' % name
    jobs.pop(key, None)
    if name in os.environ['TEST'].split():
        jobs[key] = {'Label': 'sweet.' + name, 'ProgramArguments': program, 'RunAtLoad': True, 'LaunchOnlyOnce': True,
                     'UserName': 'root' if name == 'mmcheck' else 'mobile',
                     'AbandonProcessGroup': True, 'StandardOutPath': '/private/var/tmp/sweet-%s.log' % name,
                     'StandardErrorPath': '/private/var/tmp/sweet-%s-err.log' % name}
with open(sys.argv[1], 'wb') as f:
    plistlib.dump(d, f, fmt=plistlib.FMT_BINARY)
PY
echo "install: $(ls "$B" | tr '\n' ' ')| test jobs: ${TEST:-none}"
