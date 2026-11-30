#!/bin/sh
# usage: make-fix35.sh DROP-FIX34.zip [OUTDIR] -> drop-fix35.zip
# fix35 is glargs only, on fix34's libraries and kernel (payload-fix34): glblit back to its default (1). Since round af
# every drop said glblit=0, so CoreAnimation drew straight into the display surface's memory (imported, linear) and
# every widget material read its backdrop from there. fix34 named the slow chains: small CA textures (174x174 ..
# 796x902) at a fixed ~32 ms for 9 draws whatever their size, all of them reading texture 5, the surface's memory.
# With glblit=1 the frame is drawn into a texture of the library's own (the GPU's own layout) and copied into the
# surface once at the frame's end (~2 ms, fix33's glbench). The measurement of fix34 stays (glchain, 0174's times).
set -e
B=${1:?usage: make-fix35.sh DROP-FIX34.zip [OUTDIR]}
OUT=${2:-out}
rm -rf "$OUT/drop-fix35" "$OUT/drop-fix35.zip"
mkdir -p "$OUT/drop-fix35"
unzip -q -o "$B" -d "$OUT/drop-fix35"
[ -f "$OUT/drop-fix35/usr/local/lib/libsweet-gl.dylib" ] || { echo "not a drop with libsweet-gl" >&2; exit 1; }
grep -a -q 'sweetdrm-chains-%u.log' "$OUT/drop-fix35/usr/local/lib/libOSMesa.8.dylib" || { echo "not fix34's libraries" >&2; exit 1; }
printf 'apply\n' > "$OUT/drop-fix35/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1\n' > "$OUT/drop-fix35/var/sweet/glargs"
(cd "$OUT/drop-fix35" && zip -q -r ../drop-fix35.zip . && find . -type f | sort)
ls -l "$OUT/drop-fix35.zip"
echo "on the phone: rm -rf drop-fix35 && unzip -o drop-fix35.zip -d drop-fix35 && python3 pack-dropbox.py dropbox.map.json drop-fix35"
