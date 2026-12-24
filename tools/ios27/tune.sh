#!/bin/bash
# tune.sh ROOT TOOLS     What iOS 27 needs changed in its files to run on the Moto G05 (as root, on the directory stage.py made).
# TOOLS = scion-kernel's tools/ios27 (MIT-0): its steps, with what this phone needs. Each may run twice.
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
