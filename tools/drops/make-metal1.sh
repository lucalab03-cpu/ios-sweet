#!/bin/sh
# usage: make-metal1.sh [OUTDIR] -> drop-metal1.zip
# metal1 (payload-fix42, kernel and libraries unchanged): CoreAnimation back on Metal (SweetMTLDriver -> metal2vulkan
# -> PanVK) to measure it against the OpenGL ES path on the same widgets page, with today's kernel. No libraries in
# the drop: root.cmd removes /var/sweet/gl (backboardd-wrap then gives backboardd no libsweet-gl and the Metal driver
# gives it a device) and restarts backboardd once (cp -n: the stamp is new only on the first boot, so later boots
# start on Metal without a restart). The next OpenGL drop brings /var/sweet/gl back (make-fix*.sh always add it).
set -e
OUT=${1:-out}
D=$OUT/drop-metal1
rm -rf "$D" "$OUT/drop-metal1.zip"
mkdir -p "$D/var/sweet"
cat > "$D/var/sweet/root.cmd" <<'CMD'
apply
rm /var/sweet/gl
cp -n /var/sweet/root.cmd /var/sweet/metal1.stamp
restart backboardd.orig /var/sweet/metal1.stamp
CMD
(cd "$D" && zip -q -r ../drop-metal1.zip . && find . -type f | sort)
ls -l "$OUT/drop-metal1.zip"
echo "on the PC: rm -rf drop-metal1 && unzip -o drop-metal1.zip -d drop-metal1 && python3 pack-dropbox.py dropbox.map.json drop-metal1"
