#!/bin/sh
# usage: make-fix37.sh DROP-FIX34.zip [OUTDIR] -> drop-fix37.zip
# fix37 is glargs only, on fix34's libraries and kernel (payload-fix34): fix35's glargs plus glskip=54. fix36's trace
# named the 9-draw, 32-43 ms batches: program 7 (a copy), 9 (alpha), 74 (the widget platter, 338x338) and six draws
# of program 54 -- GL_LINES, 1536 vertices each, additive (ONE, ONE), alpha 0.006-0.32, a one-colour shader. With
# program 54 left out (eagl's glskip), the slow chains say whether those lines are the cost (if not: program 74 next).
set -e
B=${1:?usage: make-fix37.sh DROP-FIX34.zip [OUTDIR]}
OUT=${2:-out}
rm -rf "$OUT/drop-fix37" "$OUT/drop-fix37.zip"
mkdir -p "$OUT/drop-fix37"
unzip -q -o "$B" -d "$OUT/drop-fix37"
[ -f "$OUT/drop-fix37/usr/local/lib/libsweet-gl.dylib" ] || { echo "not a drop with libsweet-gl" >&2; exit 1; }
grep -a -q 'sweetdrm-chains-%u.log' "$OUT/drop-fix37/usr/local/lib/libOSMesa.8.dylib" || { echo "not fix34's libraries" >&2; exit 1; }
printf 'apply\n' > "$OUT/drop-fix37/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1 glskip=54\n' > "$OUT/drop-fix37/var/sweet/glargs"
(cd "$OUT/drop-fix37" && zip -q -r ../drop-fix37.zip . && find . -type f | sort)
ls -l "$OUT/drop-fix37.zip"
echo "on the phone: rm -rf drop-fix37 && unzip -o drop-fix37.zip -d drop-fix37 && python3 pack-dropbox.py dropbox.map.json drop-fix37"
