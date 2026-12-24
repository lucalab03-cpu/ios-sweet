#!/bin/bash
# tune.sh ROOT TOOLS [DARWIN-HEADERS]     What iOS 27 needs changed in its files to run on the Moto G05 (as root, on the directory stage.py made).
# TOOLS = scion-kernel's tools/ios27 (MIT-0): its steps, with what this phone needs. Each may run twice.
# DARWIN-HEADERS (tools/sweetsbar/linux/build.sh says which): then the program that takes new files from Android is built too (drop/).
set -euo pipefail
R=${1:?usage: tune.sh ROOT TOOLS}; T=${2:?usage: tune.sh ROOT TOOLS}; S=$T/fullroot/steps.d; HERE=$(cd "$(dirname "$0")" && pwd)
command -v plutil >/dev/null || { mkdir -p /tmp/tune-bin; printf '#!/bin/sh\nexit 0\n' > /tmp/tune-bin/plutil; chmod +x /tmp/tune-bin/plutil; PATH=$PATH:/tmp/tune-bin; }
# the cores have no pointer authentication: Apple's arm64e programs as plain arm64
python3 -I "$T/fullroot/pipeline/root/macho-rewrite.py" "$T/a64e/a64e-rewrite.py" "$R"
# jobs for hardware that is not here (yet)
python3 "$S/edit-launchd.py" "$R" "$T/fullroot/lists" --set bp --gpsd-off
SCION_STATUSBAR_PROVIDER= python3 "$S/edit-prefs.py" "$R"
bash "$S/50-xpc-disable.sh" "$R"
bash "$S/70-lsd-extkit.sh" "$R"
# without bluetoothd audiomxd's Bluetooth plug-in asks for it without a pause
bash "$S/93-bt-hal-plugin.sh" "$R"
python3 "$HERE/tune.py" "$R"
if [ -n "${3:-}" ]; then
	# in the place of a boot task for Apple's updates; the box is made here, whole, so that Android finds it in one piece
	[ -e "$R/usr/libexec/MSUEarlyBootTask.apple" ] || mv "$R/usr/libexec/MSUEarlyBootTask" "$R/usr/libexec/MSUEarlyBootTask.apple"
	PROGRAM=1 LD64=${LD64:-ld64.lld-18} NM=${NM:-llvm-nm-18} sh "$HERE/../sweetsbar/linux/build.sh" "$3" "$R/usr/libexec/com.apple.MSUEarlyBootTask" "$HERE/drop/sweet-drop.c"
	# the linker signs with the file's name, and launchd panics unless a boot task's identity is com.apple. and its name
	mv "$R/usr/libexec/com.apple.MSUEarlyBootTask" "$R/usr/libexec/MSUEarlyBootTask"
	chmod 755 "$R/usr/libexec/MSUEarlyBootTask"
	mkdir -p "$R/private/var/sweet"
	truncate -s 256M "$R/private/var/sweet/dropbox.bin"
fi
