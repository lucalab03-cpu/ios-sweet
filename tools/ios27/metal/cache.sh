#!/bin/bash
# cache.sh MM_PIPELINES LIBRARIES BUILD OUT JOURNAL...
#   The shader cache for a driver that is not here: OUT/mali-metal/<key>.bin, for /private/var/local/m2v-cache/u501 and u276.
#   MM_PIPELINES   the host's (make -C mali-metal pipelines; against a Mesa without assertions it is ten times as fast)
#   LIBRARIES      a list of iOS's .metallib files, one a line: QuartzCore's and RenderBox's first (a name can be in several)
#   BUILD          the UUID of the phone's libmali_metal.dylib without dashes (llvm-objdump --private-headers): it is in every key
#   JOURNAL        the pipelines.log files of u501 and u276, from the phone (ios27.sh log) or from QEMU
#   ONLY=rb        RenderBox's alone, half as many: what u276 (the icons' and widgets' programs) needs
#   BI_SCHED_TRIES in how many ways the compiler looks for each block's schedule (64 here; 8 on the phone): better shaders, slower to make
#   What comes out is made from Apple's libraries: never in git or CI.
set -eu
export BI_SCHED_TRIES=${BI_SCHED_TRIES:-64}
[ $# -ge 5 ] || { sed -n 2,10p "$0"; exit 2; }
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
for f in ca rb; do
	[ "$f ${ONLY:-}" != "ca rb" ] || continue
	grep '^R' "$t/$f" | split -n r/4 - "$t/r."
	for p in a b c d; do { grep '^S' "$t/$f"; cat "$t/r.a$p"; } > "$t/$f$p"; done
	[ $f = rb ] || { grep '^K' "$t/ca" || true; } >> "$t/caa"
	for p in a b c d; do one "$t/$f$p" & done; wait
done
grep -h 'distinct\|not supported: [^m]' "$t"/*.txt | cut -c1-200
echo "$(ls "$out/mali-metal" | wc -l) shaders in $out"
