#!/bin/sh
# usage: make-fix36.sh DROP-FIX34.zip [OUTDIR] -> drop-fix36.zip
# fix36 is glargs only, on fix34's libraries and kernel (payload-fix34): fix35's glargs (glblit at its default) plus a
# GL trace of two frames with the shaders' text, started by the first blur of the widgets page (gltrace_function=38,
# as fix24): which programs make the 9-draw, ~32 ms batches into CA's 796x902 textures that fix35 left. In the same
# boot the user turns on Settings > Accessibility > Display & Text Size > Reduce Transparency and opens the widgets
# page again: the frame lines before and after say how much of what is left is the blurs.
set -e
B=${1:?usage: make-fix36.sh DROP-FIX34.zip [OUTDIR]}
OUT=${2:-out}
rm -rf "$OUT/drop-fix36" "$OUT/drop-fix36.zip"
mkdir -p "$OUT/drop-fix36"
unzip -q -o "$B" -d "$OUT/drop-fix36"
[ -f "$OUT/drop-fix36/usr/local/lib/libsweet-gl.dylib" ] || { echo "not a drop with libsweet-gl" >&2; exit 1; }
grep -a -q 'sweetdrm-chains-%u.log' "$OUT/drop-fix36/usr/local/lib/libOSMesa.8.dylib" || { echo "not fix34's libraries" >&2; exit 1; }
printf 'apply\n' > "$OUT/drop-fix36/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1 gltrace_function=38 gltrace_frames=2 gltrace_place=-100000,-100000,100000,100000 gltrace_shaders=1\n' > "$OUT/drop-fix36/var/sweet/glargs"
(cd "$OUT/drop-fix36" && zip -q -r ../drop-fix36.zip . && find . -type f | sort)
ls -l "$OUT/drop-fix36.zip"
echo "on the phone: rm -rf drop-fix36 && unzip -o drop-fix36.zip -d drop-fix36 && python3 pack-dropbox.py dropbox.map.json drop-fix36"
