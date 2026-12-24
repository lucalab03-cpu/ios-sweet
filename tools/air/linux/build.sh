#!/bin/sh
# libsweet-air.dylib (Mesa + the AIR frontend, tools/air) built on Linux, for when GitHub has no Mac free.
#
#   build.sh MESA ZIG-LIB OUT
#
# MESA: Mesa 25.0.7 patched as air-ios.yml does it (patch-mesa.py, endian.py, patch-air.py mesa). ZIG-LIB: see sdk.sh. OUT
# gets OUT/libsweet-air.dylib, OUT/libsweet-air.unstripped.dylib and the logs. Needs clang, lld and llvm 18, meson, ninja,
# bison, flex, python3 with mako, yaml and packaging. The Metal side (libsweet-air-metal.dylib) needs Apple's headers and a Mac.
# What the library takes from iOS must be in imports.txt (what the Mac-built one took, from drop-air58, and since air73 four of
# libSystem's public calls, as old as iOS: funopen, semaphore_create, _signal, _wait): a call beyond that list
# stops the build, since nothing here can say whether the phone has it.
set -eu
MESA=$(cd "$1" && pwd) ZIG=$(cd "$2" && pwd)
mkdir -p "$3"
OUT=$(cd "$3" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
"$HERE/sdk.sh" "$ZIG" "$OUT/sdk"

cd "$MESA"
meson setup "$OUT/build" --cross-file "$OUT/sdk/ios.cross" --prefix /usr/local \
	-Dbuildtype=release -Dsweet-ios=true -Dgallium-drivers=panfrost,softpipe \
	-Dvulkan-drivers= -Dllvm=disabled -Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled \
	-Dgles1=disabled -Dgles2=enabled -Dopengl=true -Dosmesa=true -Dshared-glapi=enabled \
	-Dshader-cache=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dzstd=disabled -Dlmsensors=disabled -Dvalgrind=disabled \
	-Dlibunwind=disabled -Dgallium-va=disabled -Dgallium-vdpau=disabled -Dgallium-xa=disabled \
	-Dtools= -Dbuild-tests=false -Dmesa-clc=auto -Dprecomp-compiler=auto > "$OUT/configure.log" 2>&1 \
	|| { tail -40 "$OUT/configure.log"; exit 1; }
LIB=src/gallium/targets/osmesa/libOSMesa.8.dylib
ninja -k 0 -C "$OUT/build" $LIB > "$OUT/build.log" 2>&1 || { grep -E 'error:|FAILED:' "$OUT/build.log" | sort -u | head -40; exit 1; }
grep -E 'warning: .*(air_metal|air_to_nir|sweet_air)' "$OUT/build.log" | sort -u | head -20 || true

cp "$OUT/build/$LIB" "$OUT/libsweet-air.unstripped.dylib"
llvm-install-name-tool-18 -id /usr/local/lib/libsweet-air.dylib "$OUT/libsweet-air.unstripped.dylib"
cp "$OUT/libsweet-air.unstripped.dylib" "$OUT/libsweet-air.dylib"
llvm-strip-18 -x "$OUT/libsweet-air.dylib"		# (it signs the pages again)
# (what dyld binds, not the symbol table: lld leaves an unused dyld_stub_binder there)
llvm-objdump-18 --macho --chained-fixups "$OUT/libsweet-air.dylib" | sed -n 's/.*name_offset.*(\(.*\)).*/\1/p' | sort -u > "$OUT/imports.txt"
[ "$(wc -l < "$OUT/imports.txt")" -gt 200 ] || { echo "imports not read: $(wc -l < "$OUT/imports.txt")" >&2; exit 1; }
if new=$(LC_ALL=C sort "$HERE/imports.txt" "$HERE/imports.txt" "$OUT/imports.txt" | uniq -u | grep .); then
	echo "taken from iOS, and not by the Mac-built library:" $new >&2
	exit 1
fi
python3 "$HERE/signed.py" "$OUT/libsweet-air.dylib"
