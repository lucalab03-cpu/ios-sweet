#!/bin/sh
# usage: make-fix33.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR] -> drop-fix33.zip
# fix33 is M1+M2 of the GPU plan, one boot, one drop:
#   glchain=1   every SUBMIT is written to /var/tmp/sweetdrm-chains.log with its target, size and draws, and the kernel
#               (0172) charges the slow chains to the same address: tools/gpuprofile.py joins them, so the 24-26 ms
#               chains get a name instead of a guess. Nothing is forced to flush: the chains are the frames' own.
#   glbench=8   once, three frames in: 8 full-surface copies and 8 clears, timed on the GPU: the memory ceiling that
#               "1.24 ms a chain" has to be read against.
# ARTIFACT.zip is either a sweet-bundle (has drop/) or the mesa-ios artifact alone (out/usr/local/lib/...); with the
# artifact alone PREV-DROP-DIR must be a drop of the same generation, whose files it keeps and whose libs it replaces.
set -e
B=${1:?usage: make-fix33.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR]}
OUT=${2:-out}
PREV=$3
IN=$OUT/in-fix33

count() { grep -a -o "$1" "$2" 2>/dev/null | wc -l | tr -d ' '; }
py=""; for p in python3 python; do $p -c 'import zipfile' >/dev/null 2>&1 && { py=$p; break; }; done
archive() {
	if command -v zip >/dev/null 2>&1; then
		(cd "$1" && zip -q -r "$2" . && find . -type f | sort)
	elif [ -n "$py" ]; then
		(cd "$1" && $py -c 'import os,sys,zipfile
z = zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED)
for d, _, fs in os.walk("."):
	for f in fs:
		p = os.path.join(d, f)
		z.write(p, os.path.relpath(p, os.curdir))
z.close()' "$2" && find . -type f | sort)
	else
		echo "neither zip nor python: cannot make the archive" >&2; return 1
	fi
}

rm -rf "$IN" && mkdir -p "$IN"
unzip -q -o "$B" -d "$IN"
BASE=$IN/drop
if [ ! -d "$BASE" ]; then
	if [ -z "$PREV" ] || [ ! -d "$PREV" ]; then
		echo "not a bundle and no PREV-DROP-DIR: cannot tell what the drop around the shim is" >&2; exit 1
	fi
	BASE=$IN/base
	cp -R "$PREV/." "$BASE"
	for d in usr/local/lib usr/local/bin usr/local/libexec usr/lib; do
		[ -d "$IN/out/$d" ] || continue
		mkdir -p "$BASE/$d"
		cp -R "$IN/out/$d/." "$BASE/$d/"
	done
fi
[ -f "$BASE/usr/local/lib/libsweet-gl.dylib" ] || { echo "no libsweet-gl in the artifact" >&2; exit 1; }
grep -E '^(xnu|mesa-ios) ' "$IN/RUNS.txt" 2>/dev/null || true
printf 'shim: %s x "glchain: a line for every", %s x "gb: copy", %s x glbench\n' \
	"$(count 'glchain: a line for every' "$BASE/usr/local/lib/libsweet-gl.dylib")" \
	"$(count 'gb: copy' "$BASE/usr/local/lib/libsweet-gl.dylib")" \
	"$(count 'glbench=' "$BASE/usr/local/lib/libsweet-gl.dylib")"

rm -rf "$OUT/drop-fix33" "$OUT/drop-fix33.zip"
mkdir -p "$OUT/drop-fix33/var/sweet"
cp -R "$BASE/." "$OUT/drop-fix33/"
[ -f "$OUT/drop-fix33/var/sweet/gl" ] || : > "$OUT/drop-fix33/var/sweet/gl"
{
	if [ -f "$OUT/drop-fix33/var/sweet/outbox.list" ]; then
		cat "$OUT/drop-fix33/var/sweet/outbox.list"
	fi
	echo "/var/tmp/sweetdrm-chains.log"
} | awk '!seen[$0]++' > "$OUT/drop-fix33/var/sweet/outbox.list"
printf 'apply\n' > "$OUT/drop-fix33/var/sweet/root.cmd"
printf 'glwait=0 glblit=0 glstats=1 touch_lat=1 glslow=20000 glchain=1 glbench=8\n' > "$OUT/drop-fix33/var/sweet/glargs"
archive "$OUT/drop-fix33" ../drop-fix33.zip
ls -l "$OUT/drop-fix33.zip"
echo "on the phone: rm -rf drop-fix33 && unzip -o drop-fix33.zip -d drop-fix33 && python3 pack-dropbox.py dropbox.map.json drop-fix33"
