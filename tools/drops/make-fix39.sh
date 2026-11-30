#!/bin/sh
# usage: make-fix39.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR] -> drop-fix39.zip
# fix39 sends CoreAnimation's spans as one mask a draw (eagl.c span_mask): fix38's quads still left 9-draw batches of
# ~14.5 ms whatever the target's size (the cost goes with the primitives). Where it is exact (CA's span program, blending
# ONE/ONE, width 1, an 8-bit target, every line a row's span), the spans are added up on the processor into a texture
# and drawn as one quad; otherwise fix38's quads. glargs as fix38. Kernel unchanged: payload-fix34.
# ARTIFACT.zip is either a sweet-bundle (has drop/) or the mesa-ios artifact alone (out/usr/local/lib/...); with the
# artifact alone PREV-DROP-DIR must be a drop of the same generation, whose files it keeps and whose libs it replaces.
set -e
B=${1:?usage: make-fix39.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR]}
OUT=${2:-out}
PREV=$3
IN=$OUT/in-fix39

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
printf 'shim: %s x "glchain: a line for every", %s x "span draws as masks"\n' \
	"$(count 'glchain: a line for every' "$BASE/usr/local/lib/libsweet-gl.dylib")" \
	"$(count 'span draws as masks' "$BASE/usr/local/lib/libsweet-gl.dylib")"
[ "$(count 'span draws as masks' "$BASE/usr/local/lib/libsweet-gl.dylib")" != 0 ] || { echo "libsweet-gl without fix39" >&2; exit 1; }

rm -rf "$OUT/drop-fix39" "$OUT/drop-fix39.zip"
mkdir -p "$OUT/drop-fix39/var/sweet"
cp -R "$BASE/." "$OUT/drop-fix39/"
[ -f "$OUT/drop-fix39/var/sweet/gl" ] || : > "$OUT/drop-fix39/var/sweet/gl"
# the chain logs are in /var/tmp/sweet*, which the fetch takes anyway: fix33's outbox.list line made them twice
printf '# fix39: nothing beyond /var/tmp/sweet*\n' > "$OUT/drop-fix39/var/sweet/outbox.list"
printf 'apply\n' > "$OUT/drop-fix39/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1\n' > "$OUT/drop-fix39/var/sweet/glargs"
archive "$OUT/drop-fix39" ../drop-fix39.zip
ls -l "$OUT/drop-fix39.zip"
echo "on the phone: rm -rf drop-fix39 && unzip -o drop-fix39.zip -d drop-fix39 && python3 pack-dropbox.py dropbox.map.json drop-fix39"
