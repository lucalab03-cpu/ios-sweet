#!/bin/sh
# libvulkan_panfrost.dylib (PanVK, Mesa 26.2.7) for iOS built on Linux, for when GitHub has no Mac free: panvk-ios.yml's build with
# tools/air/linux's toolchain (Apple's open-source headers and symbol lists from Zig, clang and lld 18).
#
#   build.sh MESA ZIG-LIB HOST-TOOLS OUT
#
# MESA: Mesa 26.2.7 patched by patch-panvk.py, then by tools/air/linux/endian.py. ZIG-LIB: see tools/air/linux/sdk.sh. HOST-TOOLS: a
# directory with this computer's mesa_clc, vtn_bindgen2 and panfrost_compile of the same tree (host-tools.sh). OUT gets
# OUT/libvulkan_panfrost.dylib, OUT/libvulkan_panfrost.unstripped.dylib and the logs. Needs clang, lld and llvm 18, meson, ninja, bison,
# flex, python3 with mako, yaml and packaging.
# What the library takes from iOS must be in imports.txt (air's list, tools/air/linux, and libSystem's, zlib's and the C library's calls of
# this one, all older than iOS 16): a call beyond that list stops the build, since nothing here can say whether the phone has it.
set -eu
MESA=$(cd "$1" && pwd) ZIG=$(cd "$2" && pwd) TOOLS=$(cd "$3" && pwd)
mkdir -p "$4"
OUT=$(cd "$4" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
"$HERE/../../air/linux/sdk.sh" "$ZIG" "$OUT/sdk"
# bind opcodes, not chained fixups: unflat.py takes Mesa's 7400 lookups of undefined entrypoints out of them
sed -i 's/-Wl,-fixup_chains/-Wl,-no_fixup_chains/' "$OUT/sdk/ios.cross"

cd "$MESA"
PATH="$TOOLS:$PATH" meson setup "$OUT/build" --cross-file "$OUT/sdk/ios.cross" --prefix /usr/local \
	-Dbuildtype=release -Dsweet-ios=true -Dvulkan-drivers=panfrost -Dgallium-drivers= -Dplatforms= \
	-Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
	-Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system -Dspirv-tools=disabled \
	-Dshader-cache=enabled -Dxmlconfig=disabled -Dexpat=disabled -Dzstd=disabled -Dlmsensors=disabled \
	-Dvalgrind=disabled -Dlibunwind=disabled -Dtools= -Dbuild-tests=false -Dvideo-codecs= -Dvulkan-layers= \
	> "$OUT/configure.log" 2>&1 || { tail -40 "$OUT/configure.log"; exit 1; }
LIB=src/panfrost/vulkan/libvulkan_panfrost.dylib
PATH="$TOOLS:$PATH" ninja -k 0 -C "$OUT/build" $LIB > "$OUT/build.log" 2>&1 || { grep -E 'error:|FAILED:' "$OUT/build.log" | sort -u | head -60; exit 1; }

cp "$OUT/build/$LIB" "$OUT/libvulkan_panfrost.unstripped.dylib"
llvm-install-name-tool-18 -id /usr/local/lib/libvulkan_panfrost.dylib "$OUT/libvulkan_panfrost.unstripped.dylib"
cp "$OUT/libvulkan_panfrost.unstripped.dylib" "$OUT/libvulkan_panfrost.dylib"
llvm-strip-18 -x "$OUT/libvulkan_panfrost.dylib"
# the lookups of entrypoints nobody defines out of the bind opcodes, and the pages signed again (unflat.py)
python3 -I "$HERE/../unflat.py" "$OUT/libvulkan_panfrost.dylib" "$OUT/bound.dylib" --resign
mv "$OUT/bound.dylib" "$OUT/libvulkan_panfrost.dylib"
for table in bind lazy-bind weak-bind; do llvm-objdump-18 --macho --$table "$OUT/libvulkan_panfrost.dylib"; done \
	| awk 'NF > 4 && $NF != "symbol" { print $NF }' | LC_ALL=C sort -u > "$OUT/imports.txt"
[ "$(wc -l < "$OUT/imports.txt")" -gt 200 ] || { echo "imports not read: $(wc -l < "$OUT/imports.txt")" >&2; exit 1; }
if new=$(LC_ALL=C comm -13 "$HERE/imports.txt" "$OUT/imports.txt" | grep .); then
	echo "taken from iOS, and not in imports.txt:" $new >&2
	exit 1
fi
llvm-nm-18 -gU "$OUT/libvulkan_panfrost.dylib" | grep -qE ' _vk(_icd)?GetInstanceProcAddr$' || { echo "vkGetInstanceProcAddr is not exported" >&2; exit 1; }
python3 "$HERE/../../air/linux/signed.py" "$OUT/libvulkan_panfrost.dylib"
