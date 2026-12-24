#!/bin/sh
# Mesa's own compile tools for this computer (mesa_clc, vtn_bindgen2, panfrost_compile): they turn Mesa's OpenCL C and the Mali's internal
# shaders into what the iOS build (build.sh) holds.
#
#   host-tools.sh MESA OUT
#
# MESA: the tree build.sh takes. OUT gets OUT/bin. Needs LLVM 20 with clang, libclc and the SPIR-V translator (llvm-20-dev, libclang-20-dev,
# libclang-cpp20-dev, libclc-20-dev, libllvmspirvlib-20-dev), libspirv-tools-dev, libdrm-dev.
set -eu
MESA=$(cd "$1" && pwd)
mkdir -p "$2/bin"
OUT=$(cd "$2" && pwd)
cat > "$OUT/native.ini" <<X
[binaries]
llvm-config = 'llvm-config-20'
X
cd "$MESA"
meson setup "$OUT/build" --native-file "$OUT/native.ini" -Dbuildtype=release -Dgallium-drivers= -Dvulkan-drivers=panfrost -Dplatforms= \
	-Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=enabled -Dshared-llvm=enabled \
	-Dmesa-clc=enabled -Dprecomp-compiler=enabled -Dshader-cache=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dzstd=disabled \
	-Dlmsensors=disabled -Dvalgrind=disabled -Dlibunwind=disabled -Dtools= -Dbuild-tests=false -Dvideo-codecs= \
	> "$OUT/configure.log" 2>&1 || { tail -40 "$OUT/configure.log"; exit 1; }
for tool in src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2 src/panfrost/clc/panfrost_compile; do
	ninja -C "$OUT/build" $tool > "$OUT/build.log" 2>&1 || { grep -E 'error:|FAILED:' "$OUT/build.log" | sort -u | head -40; exit 1; }
	ln -sf "$OUT/build/$tool" "$OUT/bin/"
done
