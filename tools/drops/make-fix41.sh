#!/bin/sh
# usage: make-fix41.sh DROP-FIX39.zip [OUTDIR] -> drop-fix41.zip
# fix41 = fix40 with a profile that ends in time: fix40's 4800 tries took longer than 2 minutes (each try suspends the
# thread and walks its stack; naming comes after) and both fetches came before "samples taken". Here 60 s after
# root.cmd, 1500 tries every 25 ms, on backboardd's display thread and SpringBoard's main thread; fetch at 6+ minutes.
set -e
B=${1:?usage: make-fix41.sh DROP-FIX39.zip [OUTDIR]}
OUT=${2:-out}
rm -rf "$OUT/drop-fix41" "$OUT/drop-fix41.zip"
mkdir -p "$OUT/drop-fix41"
unzip -q -o "$B" -d "$OUT/drop-fix41"
grep -a -q 'span draws as masks' "$OUT/drop-fix41/usr/local/lib/libsweet-gl.dylib" || { echo "not fix39's libraries" >&2; exit 1; }
printf 'apply\nrun /usr/local/bin/sweetstack prof 60 1500 25 backboardd.orig com.apple.coreanimation.display.primary\nrun /usr/local/bin/sweetstack prof 61 1500 25 SpringBoard #0\n' > "$OUT/drop-fix41/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1\n' > "$OUT/drop-fix41/var/sweet/glargs"
(cd "$OUT/drop-fix41" && zip -q -r ../drop-fix41.zip . && find . -type f | sort)
ls -l "$OUT/drop-fix41.zip"
echo "on the phone: rm -rf drop-fix41 && unzip -o drop-fix41.zip -d drop-fix41 && python3 pack-dropbox.py dropbox.map.json drop-fix41"
