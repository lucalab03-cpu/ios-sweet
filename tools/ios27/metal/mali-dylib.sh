#!/bin/sh
# libmali_metal.dylib for iOS 27 on the G05, and its test program mmtest (run by mmcheck), made on Linux: mali-metal and native-metal of Scion-Project/scion-kernel (with
# scion-v7.patch: Bifrost v7), their AIR front end and Mesa's Panfrost, over SweetMali (drm/). What tools/ios27/metal2/mk-mmtest.sh
# (TARGETS=dylib) does there on a Mac for the Galaxy S9.
#
#   mali-dylib.sh SCION SDK MESA-BUILD OUT
#
# SCION: the patched tree. SDK: tools/air/linux/sdk.sh's output. MESA-BUILD: mesa-ios.sh's.
set -eu
SCION=$(cd "$1" && pwd) SDK=$(cd "$2" && pwd) MB=$(cd "$3" && pwd)
mkdir -p "$4"
OUT=$(cd "$4" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
MM=$SCION/mali-metal NM=$SCION/native-metal AIR=$SCION/tools/mesa/air BRIDGE=$SCION/tools/ios27/metal2/bridge
O=$OUT/obj
rm -rf "$O" && mkdir -p "$O/gen"

# the generated table of the driver's calls (a refusing stub for each one it does not have)
python3 "$NM/tools/gen-stubs.py" "$BRIDGE/NativeMetalObjects.h" "$O/gen" "$NM"/src/*/*.c
sed 's/libpan-arch-v6/libpan-arch-v7/' "$SCION/tools/ios27/metal2/mesa-cflags.py" > "$O/mesa-cflags.py"
python3 "$O/mesa-cflags.py" "$MB" "$O/mesa.cflags"
MESA=$(cat "$O/mesa.cflags")
COMMON="-O2 -g -Wall -Wno-unused-function -Wno-unknown-warning-option"
# (what a program's file of last time is good for: this driver and this compiler, recall.c)
STAMP=0x$(cat "$MM"/src/*.[ch] "$NM"/src/*/*.[ch] "$AIR"/*.[ch] "$MB/src/panfrost/compiler/bifrost/libpanfrost_bifrost.a" \
	"$MB/src/panfrost/compiler/libpanfrost_compiler.a" "$MB/src/compiler/nir/libnir.a" | sha256sum | cut -c1-8)
# RECALL_STAMP: the last driver's, when nothing of the compiler or of the file's form changed: the phone keeps what it learned
STAMP=${RECALL_STAMP:-$STAMP}
echo "$STAMP" > "$OUT/recall.stamp"
FLAGS="-std=c11 $COMMON -DMM_RECALL_STAMP=${STAMP}u -Werror -DPAN_ARCH=7 -I$MM/include -I$MM/src -I$NM/include -I$NM/src -I$MM/tables/include -I$HERE/drm -I$HERE/include -I$BRIDGE -I$O/gen -I$AIR"
for s in $(sed -n 's/^for s in \(mm_tri_vs .*\); do$/\1/p' "$SCION/tools/ios27/metal2/mk-mmtest.sh"); do
	"${LLVM_AS:-llvm-as-18}" "$MM/shaders/$s.ll" -o "$O/gen/$s.bc"
	set -- "$@" "${s}_bc=$O/gen/$s.bc"
done
shift 4
python3 "$MM/shaders/embed.py" "$O/gen/mm_tri_air.h" "$@"

rm -f "$O/jobs"
job() { src=$1; shift; echo "$SDK/cc $* -c $src -o $O/$(basename "$src" .c).o" >> "$O/jobs"; }
for f in encoder frame shaders air known ramp told states gpu pass_report fake_gpu drm_gpu panel; do job "$MM/src/$f.c" $FLAGS $MESA; done
for f in "$NM"/src/*/*.c "$MM"/tables/src/mmt_raster.c "$MM"/tables/src/mmt_blend.c "$MM"/tables/src/mmt_format.c \
	"$MM"/tables/src/mmt_sampler.c "$MM"/tables/src/mmt_depth.c "$MM"/tables/src/mmt_pass.c; do job "$f" $FLAGS $MESA; done
for f in air_atomics air_groups air_bitcode air_fc air_layout air_metallib air_module air_print air_stitch air_lower_nir air_to_nir air_intrinsics; do
	job "$AIR/$f.c" -std=c11 $COMMON -Wno-override-init "-I$AIR" $MESA
done
job "$O/gen/stubs.c" -std=c11 $COMMON -Werror "-I$MM/include" "-I$NM/include" "-I$BRIDGE" "-I$O/gen"
job "$HERE/drm/sweet.mmdrm.c" -std=c11 $COMMON -Werror -D_DARWIN_C_SOURCE $MESA "-I$MM/include" "-I$HERE/drm"
[ "$(sed 's/.* //' "$O/jobs" | sort | uniq -d | wc -l)" = 0 ] || { echo "two sources with one name" >&2; exit 1; }
xargs -P "$(nproc)" -I{} sh -c '{}' < "$O/jobs"

LIBS=
for l in src/panfrost/lib/libpan-arch-v7.a src/panfrost/lib/libpan-format-v7.a src/panfrost/lib/libpanfrost_lib.a \
	src/panfrost/compiler/bifrost/libpanfrost_bifrost.a src/panfrost/compiler/midgard/libpanfrost_midgard.a \
	src/panfrost/compiler/libpanfrost_compiler.a src/panfrost/compiler/bifrost/libpanfrost_bifrost_disasm.a \
	src/panfrost/compiler/bifrost/valhall/libpanfrost_valhall_disasm.a src/panfrost/compiler/midgard/libpanfrost_midgard_disasm.a \
	src/panfrost/genxml/libpanfrost_decode.a src/panfrost/genxml/libpandecode-arch-v7.a src/panfrost/model/libpanfrost_model_lib.a \
	src/panfrost/shared/libpanfrost_shared.a src/compiler/nir/libnir.a src/compiler/libcompiler.a src/util/libmesa_util.a \
	src/util/blake3/libblake3.a src/c11/impl/libmesa_util_c11.a; do
	LIBS="$LIBS $MB/$l"
done
# CoreFoundation's names trim.c and panel.c take, beside the ones tools/air/linux/sdk.sh writes for the iOS 16 driver
F=$O/frameworks/CoreFoundation.framework
mkdir -p "$F"
cat > "$F/CoreFoundation.tbd" <<'TBD'
--- !tapi-tbd
tbd-version: 4
targets: [ arm64-ios ]
install-name: '/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation'
exports:
  - targets: [ arm64-ios ]
    symbols: [ '_CFNotificationCenterGetLocalCenter', '_CFNotificationCenterAddObserver', '_CFNotificationCenterRemoveEveryObserver', '___CFConstantStringClassReference',
      '_CFDictionaryCreate', '_CFNumberCreate', '_CFRelease', '_kCFTypeDictionaryKeyCallBacks', '_kCFTypeDictionaryValueCallBacks' ]
...
TBD
printf '_mmd_abi\n_mmd_abi_count\n_mm_set_refusal_hook\n_mm_set_log_hook\n_mm_texture_swizzle\n' > "$O/exports"
"$SDK/c++" -dynamiclib -install_name @loader_path/libmali_metal.dylib -o "$OUT/libmali_metal.unstripped.dylib" "$O"/*.o $LIBS \
	-Wl,-exported_symbols_list,"$O/exports" -Wl,-dead_strip -Wl,-fixup_chains -Wl,-adhoc_codesign -F"$O/frameworks" -framework IOKit -framework CoreFoundation -lz
cp "$OUT/libmali_metal.unstripped.dylib" "$OUT/libmali_metal.dylib"
llvm-strip-18 -x "$OUT/libmali_metal.dylib"

# mmtest: the driver's own pictures and sums against the processor's, a program of its own that needs neither Metal nor
# iOS 27 (it also runs under iOS 16 on this kernel's SweetMali)
for f in mmtest depth more scene bench tails; do
	# shellcheck disable=SC2086
	"$SDK/cc" $FLAGS $MESA -c "$MM/mmtest/$f.c" -o "$O/test-$f.ob"
done
"$SDK/c++" -o "$OUT/mmtest" "$O"/*.ob "$O"/*.o $LIBS -Wl,-dead_strip -Wl,-adhoc_codesign -F"$O/frameworks" \
	-framework IOKit -framework CoreFoundation -lz
"$SDK/cc" -O2 -Wall -Werror -D_DARWIN_C_SOURCE "$HERE/mmcheck.c" -o "$OUT/mmcheck" -Wl,-adhoc_codesign
llvm-strip-18 -x "$OUT/mmtest" "$OUT/mmcheck"
ls -l "$OUT/libmali_metal.dylib" "$OUT/mmtest" "$OUT/mmcheck"
