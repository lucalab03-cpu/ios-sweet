#!/bin/sh
# usage: make-fix34.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR] -> drop-fix34.zip
# fix34 makes fix33's join work: kernel 0174 writes every slow chain (not the first 200) with its start and end on
# mach_absolute_time, the shim writes its jc lines on the same clock, in up to 8 files of 900 KB that the fetch keeps
# whole (/var/tmp/sweetdrm-chains*.log), and libsweet-gl names the size of CoreAnimation's own textures (fix33: "0x0").
# tools/gpuprofile.py FETCH.txt log-area.txt then names each slow chain by time. Needs the 0174 kernel (payload-fix34).
# ARTIFACT.zip is either a sweet-bundle (has drop/) or the mesa-ios artifact alone (out/usr/local/lib/...); with the
# artifact alone PREV-DROP-DIR must be a drop of the same generation, whose files it keeps and whose libs it replaces.
set -e
B=${1:?usage: make-fix34.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR]}
OUT=${2:-out}
PREV=$3
IN=$OUT/in-fix34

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
printf 'shim: %s x "glchain: a line for every", %s x "sweetdrm-chains-%%u.log"\n' \
	"$(count 'glchain: a line for every' "$BASE/usr/local/lib/libsweet-gl.dylib")" \
	"$(count 'sweetdrm-chains-%u.log' "$BASE/usr/local/lib/libOSMesa.8.dylib")"
[ "$(count 'sweetdrm-chains-%u.log' "$BASE/usr/local/lib/libOSMesa.8.dylib")" != 0 ] || { echo "libOSMesa without fix34's shim" >&2; exit 1; }

rm -rf "$OUT/drop-fix34" "$OUT/drop-fix34.zip"
mkdir -p "$OUT/drop-fix34/var/sweet"
cp -R "$BASE/." "$OUT/drop-fix34/"
[ -f "$OUT/drop-fix34/var/sweet/gl" ] || : > "$OUT/drop-fix34/var/sweet/gl"
# the chain logs are in /var/tmp/sweet*, which the fetch takes anyway: fix33's outbox.list line made them twice
printf '# fix34: nothing beyond /var/tmp/sweet*\n' > "$OUT/drop-fix34/var/sweet/outbox.list"
printf 'apply\n' > "$OUT/drop-fix34/var/sweet/root.cmd"
printf 'glwait=0 glblit=0 glstats=1 touch_lat=1 glslow=20000 glchain=1\n' > "$OUT/drop-fix34/var/sweet/glargs"
archive "$OUT/drop-fix34" ../drop-fix34.zip
ls -l "$OUT/drop-fix34.zip"
echo "on the phone: rm -rf drop-fix34 && unzip -o drop-fix34.zip -d drop-fix34 && python3 pack-dropbox.py dropbox.map.json drop-fix34"
