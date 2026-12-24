#!/bin/sh
# Mesa's Panfrost libraries for iOS, made on Linux: what mali-dylib.sh links into libmali_metal.dylib.
#
#   mesa-ios.sh SCION SDK OUT
#
# SCION: scion.sh's tree. SDK: tools/air/linux/sdk.sh's output. OUT gets the build directory mali-dylib.sh takes.
# Mesa itself comes from archive.mesa3d.org with its sum checked (mali-metal/tools/mesa-host.sh, whose host build the
# driver's tests need as well). Needs meson, ninja, python3 with mako, pyyaml and packaging; about a minute after that one.
set -eu
SCION=$(cd "$1" && pwd) SDK=$(cd "$2" && pwd)
mkdir -p "$3"
OUT=$(cd "$3" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
M=$SCION/mali-metal/out/mesa/mesa-26.2.6

[ -d "$M" ] || "$SCION/mali-metal/tools/mesa-host.sh"
grep -q 'define UTIL_ARCH_LITTLE_ENDIAN 1' "$M/src/util/u_endian.h" && grep -q __BYTE_ORDER__ "$M/src/util/u_endian.h" ||
	python3 "$HERE/../../air/linux/endian.py" "$M"

# Mesa wants three programs that make shaders of its own drivers. Nothing asked for here needs their output.
mkdir -p "$OUT.tools"
for t in panfrost_compile mesa_clc vtn_bindgen2; do
	printf '#!/bin/sh\necho "%s: not built" >&2; exit 1\n' "$t" > "$OUT.tools/$t"
	chmod 755 "$OUT.tools/$t"
done
PATH=$OUT.tools:$PATH
export PATH
# our xf86drm.h goes before the system's, for Mesa's files that ask for one
sed "s|^c_args = \[|&'-I$HERE/drm', |; s|^cpp_args = \[|&'-I$HERE/drm', |" "$SDK/ios.cross" > "$OUT.cross"
[ -f "$OUT/build.ninja" ] || meson setup "$OUT" "$M" --cross-file "$OUT.cross" --wrap-mode=nofallback --buildtype=release -Db_ndebug=true \
	-Dplatforms= -Dgallium-drivers=softpipe -Dvulkan-drivers= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=true \
	-Dgles1=disabled -Dgles2=disabled -Dzstd=disabled -Dxmlconfig=disabled -Dexpat=disabled -Dvalgrind=disabled \
	-Dlibunwind=disabled -Dglvnd=disabled -Dvideo-codecs= -Dtools=panfrost -Dbuild-tests=false -Dllvm=disabled \
	-Dshader-cache=disabled -Dlmsensors=disabled -Dmesa-clc=system -Dprecomp-compiler=system
# the libraries of mali-dylib.sh's link, and the AIR front end's headers
# shellcheck disable=SC2046
ninja -C "$OUT" src/compiler/air/libair.a $(sed -n '/^for l in /,/; do$/p' "$HERE/mali-dylib.sh" | grep -o 'src/[a-zA-Z0-9_/.-]*\.a')
