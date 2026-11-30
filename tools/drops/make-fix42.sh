#!/bin/sh
# usage: make-fix42.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR] -> drop-fix42.zip
# fix42 (with kernel 0175: payload-fix42): fix41's kernel profile of backboardd on the widgets page (the render thread
# at up to 87 % of a core, a third of it in the kernel). Kernel 0175: SHA-256 with the ARMv8 SHA2 instructions (every
# Mach message is signed; 18 % of backboardd's kernel time was ccsha256_ltc_compress). eagl: surface_changed's sums
# four lanes at a time (~8 % of backboardd). glargs without glchain/glslow (a log line a SUBMIT, written each time).
# ARTIFACT.zip is either a sweet-bundle (has drop/) or the mesa-ios artifact alone (out/usr/local/lib/...); with the
# artifact alone PREV-DROP-DIR must be a drop of the same generation, whose files it keeps and whose libs it replaces.
set -e
B=${1:?usage: make-fix42.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR]}
OUT=${2:-out}
PREV=$3
IN=$OUT/in-fix42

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
[ "$(count 'span draws as masks' "$BASE/usr/local/lib/libsweet-gl.dylib")" != 0 ] || { echo "libsweet-gl without fix39+ (fix42 is built on it)" >&2; exit 1; }

rm -rf "$OUT/drop-fix42" "$OUT/drop-fix42.zip"
mkdir -p "$OUT/drop-fix42/var/sweet"
cp -R "$BASE/." "$OUT/drop-fix42/"
[ -f "$OUT/drop-fix42/var/sweet/gl" ] || : > "$OUT/drop-fix42/var/sweet/gl"
# the chain logs are in /var/tmp/sweet*, which the fetch takes anyway: fix33's outbox.list line made them twice
printf '# fix42: nothing beyond /var/tmp/sweet*\n' > "$OUT/drop-fix42/var/sweet/outbox.list"
printf 'apply\n' > "$OUT/drop-fix42/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1\n' > "$OUT/drop-fix42/var/sweet/glargs"
archive "$OUT/drop-fix42" ../drop-fix42.zip
ls -l "$OUT/drop-fix42.zip"
echo "on the phone: rm -rf drop-fix42 && unzip -o drop-fix42.zip -d drop-fix42 && python3 pack-dropbox.py dropbox.map.json drop-fix42"
