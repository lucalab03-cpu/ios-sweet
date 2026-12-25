#!/bin/bash
# cache.sh STOCK OUT TOOLS PRIVATE     iOS 27's shared cache for the Moto G05, on Linux: OUT/c is what the root carries.
#
# STOCK = the directory of dyld_shared_cache_arm64e* from the system cryptex (Apple's, the builder's own). TOOLS = scion-kernel's tools/ios27 (MIT-0): this is
# its fullroot/pipeline/cache/cache-pipeline.sh with what this phone's cores need: Cortex-A55 and A75 (ARMv8.2: LSE, FP16 and LRCPC are there, so no LSE
# step), a counter of 13 MHz (1000/13 ns a tick). PRIVATE = undef.txt (make-oracle.sh with --triple=arm64-apple-macosx, cortex-a55: every word of the cache's
# code that the core can't run) and patches.txt (s9/patches-24A446.txt). Needs clang and an "xcrun" that calls it on PATH; 15 minutes, 12 GB in OUT.
set -euo pipefail
SRC=$1; OUT=$2; TOOLS=$3; TD=$4
WORDS=$(cd "$(dirname "$0")" && pwd)/cache-words-lamu.txt       # what only this phone's screen needs
HERE=$TOOLS/fullroot/pipeline/cache; PY=python3
CC_SKIP=(libcorecrypto_noasm libcorecrypto_trace)
mkdir -p "$OUT"; cd "$OUT"; C=$OUT/c; PRE=$OUT/pre; M=$C/dyld_shared_cache_arm64e
say() { echo "== $* $(date -u +%T)"; }
say 0 copy; rm -rf "$C" "$PRE"; mkdir "$C"; cp "$SRC"/dyld_shared_cache_arm64e* "$C"/
say 0b skip map; $PY -I $HERE/textdata-guard.py map "$SRC/dyld_shared_cache_arm64e" --undef $TD/undef.txt --out "$OUT/skip.npy" | tail -5
export TEXTDATA_SKIP=$OUT/skip.npy
say 1 a64e; $PY -I $TOOLS/a64e/a64e-rewrite.py cache $M --skip "${CC_SKIP[@]}" --log "$OUT/a64e.log" | tail -5
$PY -I $TOOLS/a64e/a64e-rewrite.py verify $M --log "$OUT/a64e.log" | tail -3
say 1b stub islands; $PY -I $HERE/stubscan.py $M --fix | tail -5
say 4 a64e-rewrite2; $PY -I $TOOLS/speed/a64e-rewrite2.py cache $M --skip "${CC_SKIP[@]}" | tail -4
say 5 cachepatch
for f in "$TD/patches.txt" "$WORDS"; do
	[ -f "$f" ] || continue
	while read -r va exp new rest; do [[ $va == \#* || -z $va ]] || $PY -I $TOOLS/speed/cachepatch.py $C $va $exp $new; done < "$f"
done
say 5c swift-timebase; $PY -I $TOOLS/speed/swift-timebase.py "$C" --numer 1000 --denom 13
say 5d audio-timebase; $PY -I $TOOLS/speed/audio-timebase.py "$C" --numer 1000 --denom 13 | tail -3
say 5e cntfrq; $PY -I $TOOLS/speed/cntfrq-fix.py "$C" --freq 13000000 | tail -3
say 5b fips-seal; $PY -I $TOOLS/a64e/fips-seal.py reseal $M --ref "$SRC/dyld_shared_cache_arm64e" --log "$OUT/seal.log" | tail -4
$PY -I $TOOLS/a64e/fips-seal.py check $M --ref "$SRC/dyld_shared_cache_arm64e" | tail -4
say pre; cp -R "$C" "$PRE"
say 6 rewrite-grow; $PY $HERE/aot/rewrite-grow.py cache $M --log "$OUT/rewrite.log" > "$OUT/rewrite.out"; tail -5 "$OUT/rewrite.out"
$PY $HERE/aot/fix-cs.py $M $PRE/dyld_shared_cache_arm64e > "$OUT/fixcs.out"; tail -2 "$OUT/fixcs.out"
say 7 grow-check; $PY $HERE/aot/grow-check.py $M $PRE/dyld_shared_cache_arm64e "$OUT/rewrite.log" > "$OUT/grow-check.out" || echo "grow-check says $?"; tail -25 "$OUT/grow-check.out"
say 8 text data; $PY -I $HERE/textdata-guard.py check "$SRC/dyld_shared_cache_arm64e" "$M" --undef "$TD/undef.txt" > "$OUT/textdata.out" || echo "check says $?"; tail -5 "$OUT/textdata.out"
$PY -I $HERE/textdata-guard.py verify "$SRC/dyld_shared_cache_arm64e" "$M" --map "$TEXTDATA_SKIP" > "$OUT/textdata-verify.out" 2>&1 || echo "verify says $?"; tail -5 "$OUT/textdata-verify.out"
say 9 census; $PY -I $TOOLS/a64e/a64e-rewrite.py census $M --allow "${CC_SKIP[@]}" | tail -5
say CACHE-PIPELINE-DONE
