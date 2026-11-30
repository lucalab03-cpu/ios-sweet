#!/bin/sh
# usage: make-fix38.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR] -> drop-fix38.zip
# fix38 draws CoreAnimation's lines as quads (eagl.c line_quads): the battery widget's ring and the charging symbol,
# CA's spans one pixel high, were 768-line draws whose batches cost 32-43 ms of GPU (fix36), and with them left out
# (fix37, glskip=54) the widgets page had no chain over 5 ms. Same look, two triangles a line. glargs: fix35's
# (glblit at its default) with the chain log; no glskip. Kernel unchanged: payload-fix34.
# ARTIFACT.zip is either a sweet-bundle (has drop/) or the mesa-ios artifact alone (out/usr/local/lib/...); with the
# artifact alone PREV-DROP-DIR must be a drop of the same generation, whose files it keeps and whose libs it replaces.
set -e
B=${1:?usage: make-fix38.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR]}
OUT=${2:-out}
PREV=$3
IN=$OUT/in-fix38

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
printf 'shim: %s x "glchain: a line for every", %s x "lines drawn as quads"\n' \
	"$(count 'glchain: a line for every' "$BASE/usr/local/lib/libsweet-gl.dylib")" \
	"$(count 'lines drawn as quads' "$BASE/usr/local/lib/libsweet-gl.dylib")"
[ "$(count 'lines drawn as quads' "$BASE/usr/local/lib/libsweet-gl.dylib")" != 0 ] || { echo "libsweet-gl without fix38" >&2; exit 1; }

rm -rf "$OUT/drop-fix38" "$OUT/drop-fix38.zip"
mkdir -p "$OUT/drop-fix38/var/sweet"
cp -R "$BASE/." "$OUT/drop-fix38/"
[ -f "$OUT/drop-fix38/var/sweet/gl" ] || : > "$OUT/drop-fix38/var/sweet/gl"
# the chain logs are in /var/tmp/sweet*, which the fetch takes anyway: fix33's outbox.list line made them twice
printf '# fix38: nothing beyond /var/tmp/sweet*\n' > "$OUT/drop-fix38/var/sweet/outbox.list"
printf 'apply\n' > "$OUT/drop-fix38/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1\n' > "$OUT/drop-fix38/var/sweet/glargs"
archive "$OUT/drop-fix38" ../drop-fix38.zip
ls -l "$OUT/drop-fix38.zip"
echo "on the phone: rm -rf drop-fix38 && unzip -o drop-fix38.zip -d drop-fix38 && python3 pack-dropbox.py dropbox.map.json drop-fix38"
