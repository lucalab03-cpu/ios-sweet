#!/bin/bash
# cache.sh MM_PIPELINES LIBRARIES BUILD OUT JOURNAL...
#   The shader cache for a driver that is not here: OUT/mali-metal/<key>.bin, for /private/var/local/m2v-cache/u501 and u276.
#   MM_PIPELINES   the host's (make -C mali-metal pipelines; against a Mesa without assertions it is ten times as fast)
#   LIBRARIES      a list of iOS's .metallib files, one a line: QuartzCore's and RenderBox's first (a name can be in several)
#   BUILD          the UUID of the phone's libmali_metal.dylib without dashes (llvm-objdump --private-headers): it is in every key
#   JOURNAL        the pipelines.log files of u501 and u276, from the phone (ios27.sh log) or from QEMU
#   ONLY=rb        RenderBox's alone, half as many: what u276 (the icons' and widgets' programs) needs
#   What comes out is made from Apple's libraries: never in git or CI.
set -eu
[ $# -ge 5 ] || { sed -n 2,9p "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd); mp=$1 libs=$2 build=$3 out=$4; shift 4
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
python3 "$here/journal-cross.py" ca "$@" > "$t/ca"; python3 "$here/journal-cross.py" rb "$@" > "$t/rb"
rm -rf "$out"; mkdir -p "$out"
one() { MM_PIPELINES_BUILD=$build MM_PIPELINES_CACHE=$out MM_VISIBLE=1 MM_DEPTH=1 MM_MSAA=1 "$mp" "@$libs" "$1" > "$1.txt" 2>&1 || true; }
# (a pipeline of 2 samples a pixel is made with 4 on the phone, SampleCountTwo.h; the journal has what the program asked for)
sed -i 's/^\(R .* samples=\)2 /\14 /' "$t/ca" "$t/rb"
# (a long run's journal names the same function thousands of times, and the tool reads every line)
once() { awk '{k = $0; sub(/ t=[0-9]+/, "", k); sub(/ us=[0-9]+/, "", k); if (!seen[k]++) print}'; }
for f in ca rb; do once < "$t/$f" > "$t/x" && mv "$t/x" "$t/$f"; done
grep '^[SK]' "$t/ca" > "$t/1"; grep '^R' "$t/ca" >> "$t/1"
grep '^R' "$t/rb" | split -n r/3 - "$t/r."
for p in a b c; do { grep '^S' "$t/rb"; cat "$t/r.a$p"; } > "$t/2$p"; done
[ "${ONLY:-}" = rb ] || one "$t/1" & for p in a b c; do one "$t/2$p" & done; wait
grep -h 'distinct\|not supported: [^m]' "$t"/*.txt | cut -c1-200
echo "$(ls "$out/mali-metal" | wc -l) shaders in $out"
