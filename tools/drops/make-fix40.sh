#!/bin/sh
# usage: make-fix40.sh DROP-FIX39.zip [OUTDIR] -> drop-fix40.zip
# fix40 is a measurement on fix39's libraries (payload-fix34): fix39 left the GPU free (1 window >= 90 % busy in the
# boot) and the widgets page still at p50 15-21 / p90 ~40 ms a frame. The frames now go with the processor: ~0.28 ms
# of the render thread a draw (40-59 draws 12 ms, 80-99 20 ms, 120-139 40 ms; App Library frames have fewer draws).
# Where those 0.28 ms go: sweetstack prof on backboardd's display thread and on SpringBoard's main thread, 90 s after
# root.cmd runs, 4800 samples every 25 ms (2 minutes), with names (shared cache redacted; our libs by offset:
# llvm-nm on the dylibs of this drop).
set -e
B=${1:?usage: make-fix40.sh DROP-FIX39.zip [OUTDIR]}
OUT=${2:-out}
rm -rf "$OUT/drop-fix40" "$OUT/drop-fix40.zip"
mkdir -p "$OUT/drop-fix40"
unzip -q -o "$B" -d "$OUT/drop-fix40"
grep -a -q 'span draws as masks' "$OUT/drop-fix40/usr/local/lib/libsweet-gl.dylib" || { echo "not fix39's libraries" >&2; exit 1; }
printf 'apply\nrun /usr/local/bin/sweetstack prof 90 4800 25 backboardd.orig com.apple.coreanimation.display.primary\nrun /usr/local/bin/sweetstack prof 91 4800 25 SpringBoard #0\n' > "$OUT/drop-fix40/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1\n' > "$OUT/drop-fix40/var/sweet/glargs"
(cd "$OUT/drop-fix40" && zip -q -r ../drop-fix40.zip . && find . -type f | sort)
ls -l "$OUT/drop-fix40.zip"
echo "on the phone: rm -rf drop-fix40 && unzip -o drop-fix40.zip -d drop-fix40 && python3 pack-dropbox.py dropbox.map.json drop-fix40"
