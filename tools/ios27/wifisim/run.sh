#!/bin/sh
# run.sh TREE: bsd/dev/lamu_wifi.c of a patched kernel tree against a radio played by a thread (sim.c): a network joined, traffic both
# ways, the network lost and joined again, lost for good, left meanwhile. 37 s. "WRONG CONTENT", "missed" and "DEAF" must be 0.
# -DNEW off and an older lamu_wifi.c: what the driver did before 1/1/2027 (frames written over while the chip still held them).
set -e
HERE=$(cd "$(dirname "$0")" && pwd); TREE=$1; OUT=$(mktemp -d)
mkdir -p "$OUT/kern" "$OUT/libkern" "$OUT/mach" "$OUT/pexpert" "$OUT/sys"
for h in kern/clock.h kern/kalloc.h kern/sched_prim.h kern/thread.h libkern/libkern.h mach/mach_types.h pexpert/pexpert.h sys/random.h sys/systm.h; do
	: > "$OUT/$h"
done
cp "$HERE/sys/kpi_mbuf.h" "$TREE/bsd/sys/hakios.net.h" "$TREE/bsd/sys/hakios.sta.h" "$OUT/sys/"
sed 's/__asm__ volatile ("dsb sy" ::: "memory")/__sync_synchronize()/' "$TREE/bsd/dev/lamu_wifi.c" > "$OUT/driver.c"
clang -I"$OUT" -I"$TREE/bsd/dev" -I"$HERE" -DKERNEL -DARM64_BOARD_CONFIG_LAMU -DNEW -DWIFI_C='"driver.c"' -O1 -g -w -fwrapv -include prelude.h \
	"$HERE/sim.c" "$TREE/bsd/dev/lamu_wpa.c" -o "$OUT/sim" -lpthread
"$OUT/sim"
rm -rf "$OUT"
