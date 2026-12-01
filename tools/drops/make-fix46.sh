#!/bin/sh
# usage: make-fix46.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR] -> drop-fix46.zip
# fix46 (payload-fix42, kernel unchanged): fix45 showed the widgets page's heavy frames (121-132 draws, ~28 ms) have
# no single slow GL call and wait little for the picture, but ~42 SUBMITs each, runs of them one draw apart on the
# same framebuffer. glcause=1: libsweet-gl counts, per GL call, the SUBMITs and the waits for the GPU (WAIT_BO,
# syncobj) it caused, in the summary lines; the shim writes the GL call (or "span-mask", "between-calls") on each
# jc line ("... by glCopyTexSubImage2D").
# ARTIFACT.zip is either a sweet-bundle (has drop/) or the mesa-ios artifact alone (out/usr/local/lib/...); with the
# artifact alone PREV-DROP-DIR must be a drop of the same generation, whose files it keeps and whose libs it replaces.
set -e
B=${1:?usage: make-fix46.sh ARTIFACT.zip [OUTDIR] [PREV-DROP-DIR]}
OUT=${2:-out}
PREV=$3
IN=$OUT/in-fix46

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
printf 'libsweet-gl: %s x "fix46: GL calls"; shim: %s x "sweet_drm_waits", %s x "sweet_gl_call_name"\n' \
	"$(count 'fix46: GL calls' "$BASE/usr/local/lib/libsweet-gl.dylib")" \
	"$(count 'sweet_drm_waits' "$BASE/usr/local/lib/libOSMesa.8.dylib")" \
	"$(count 'sweet_gl_call_name' "$BASE/usr/local/lib/libOSMesa.8.dylib")"
[ "$(count 'fix46: GL calls' "$BASE/usr/local/lib/libsweet-gl.dylib")" != 0 ] || { echo "libsweet-gl without fix46" >&2; exit 1; }
[ "$(count 'sweet_gl_call_name' "$BASE/usr/local/lib/libOSMesa.8.dylib")" != 0 ] || { echo "libOSMesa without fix46" >&2; exit 1; }

rm -rf "$OUT/drop-fix46" "$OUT/drop-fix46.zip"
mkdir -p "$OUT/drop-fix46/var/sweet"
cp -R "$BASE/." "$OUT/drop-fix46/"
[ -f "$OUT/drop-fix46/var/sweet/gl" ] || : > "$OUT/drop-fix46/var/sweet/gl"
# the chain logs are in /var/tmp/sweet*, which the fetch takes anyway: fix33's outbox.list line made them twice
printf '# fix46: nothing beyond /var/tmp/sweet*\n' > "$OUT/drop-fix46/var/sweet/outbox.list"
printf 'apply\n' > "$OUT/drop-fix46/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glcause=1\n' > "$OUT/drop-fix46/var/sweet/glargs"
archive "$OUT/drop-fix46" ../drop-fix46.zip
ls -l "$OUT/drop-fix46.zip"
echo "on the phone: rm -rf drop-fix46 && unzip -o drop-fix46.zip -d drop-fix46 && python3 pack-dropbox.py dropbox.map.json drop-fix46"
