#!/bin/sh
# What of an iOS SDK the driver needs, made on Linux from open sources (2026-12-23: GitHub had no Mac free for days on end).
#
#   sdk.sh ZIG-LIB OUT
#
# ZIG-LIB: the lib directory of the Zig compiler (PyPI: ziglang 0.13.0): Apple's open-source libc headers, libc++'s headers and
# the list of libSystem's symbols. OUT gets OUT/sysroot (stubs for the linker), OUT/cc, OUT/c++ and OUT/ios.cross for meson.
# The stubs of the other libraries hold the names written here: a call that is none of them stops the link.
set -eu
ZIG=$(cd "$1" && pwd)
mkdir -p "$2"
OUT=$(cd "$2" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
SR=$OUT/sysroot
F=$SR/System/Library/Frameworks
mkdir -p "$SR/usr/lib" "$OUT/empty"

# libSystem's symbols, macOS's list with iOS's name on it (compare.py looks at what is taken from it)
sed 's/arm64-macos/arm64-ios/g' "$ZIG/libc/darwin/libSystem.tbd" > "$SR/usr/lib/libSystem.tbd"
ln -sf libSystem.tbd "$SR/usr/lib/libm.tbd"

stub()		# FILE INSTALL-NAME, the symbols on standard input
{
	mkdir -p "$(dirname "$1")"
	{
		echo '--- !tapi-tbd'
		echo 'tbd-version: 4'
		echo 'targets: [ arm64-ios ]'
		echo "install-name: '$2'"
		echo 'exports:'
		echo '  - targets: [ arm64-ios ]'
		printf '    symbols: [ %s ]\n' "$(sed "s/.*/'&'/" | paste -sd, -)"
		echo '...'
	} > "$1"
}
# iOS 16's libc++ is LLVM 14's: that release's own list of Apple's exports, those of libc++abi with them
python3 - "$HERE/libcxx14.txt" <<'PY' | stub "$SR/usr/lib/libc++.tbd" /usr/lib/libc++.1.dylib
import sys
print("\n".join(open(sys.argv[1]).read().split()))
PY
stub "$F/IOKit.framework/IOKit.tbd" /System/Library/Frameworks/IOKit.framework/Versions/A/IOKit <<'N'
_kIOMasterPortDefault
_IOServiceMatching
_IOServiceGetMatchingService
_IOServiceOpen
_IOObjectRelease
_IOConnectCallStructMethod
_IOConnectMapMemory64
_IOConnectUnmapMemory64
N
stub "$F/IOSurface.framework/IOSurface.tbd" /System/Library/Frameworks/IOSurface.framework/IOSurface <<'N'
_IOSurfaceLookup
_IOSurfaceGetID
_IOSurfaceGetAllocSize
_IOSurfaceGetWidth
_IOSurfaceGetHeight
_IOSurfaceGetBytesPerRow
_IOSurfaceGetPixelFormat
_IOSurfaceGetPlaneCount
_IOSurfaceGetBaseAddress
N
stub "$F/CoreFoundation.framework/CoreFoundation.tbd" /System/Library/Frameworks/CoreFoundation.framework/CoreFoundation <<'N'
_CFRelease
N
echo _crc32 | stub "$SR/usr/lib/libz.tbd" /usr/lib/libz.1.dylib

CLANG=${CLANG:-clang-18} CLANGXX=${CLANGXX:-clang++-18}
COMMON="--start-no-unused-arguments -target arm64-apple-ios16.0 -isysroot $SR -Wno-incompatible-sysroot -Wno-nullability-completeness -Wno-availability -mlinker-version=907"
COMMON="$COMMON --ld-path=${LD64:-/usr/bin/ld64.lld-18} --end-no-unused-arguments"
printf '#!/bin/sh\nexec %s %s -isystem %s -isystem %s "$@"\n' "$CLANG" "$COMMON" "$HERE/include" "$ZIG/libc/include/any-macos-any" > "$OUT/cc"
printf '#!/bin/sh\nexec %s %s -nostdinc++ -D_LIBCPP_ABI_VERSION=1 -D_LIBCPP_ABI_NAMESPACE=__1 -D_LIBCPP_PSTL_CPU_BACKEND_SERIAL -D_LIBCPP_HARDENING_MODE_DEFAULT=2 -isystem %s -isystem %s -isystem %s "$@"\n' \
	"$CLANGXX" "$COMMON" "$ZIG/libcxx/include" "$HERE/include" "$ZIG/libc/include/any-macos-any" > "$OUT/c++"
chmod +x "$OUT/cc" "$OUT/c++"

cat > "$OUT/ios.cross" <<X
[binaries]
c = '$OUT/cc'
cpp = '$OUT/c++'
objc = '$OUT/cc'
ar = '${AR:-llvm-ar-18}'
strip = '${STRIP:-llvm-strip-18}'
nm = '${NM:-llvm-nm-18}'
pkg-config = 'pkg-config'

[properties]
pkg_config_libdir = '$OUT/empty'

[host_machine]
system = 'darwin'
subsystem = 'ios'
kernel = 'xnu'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[built-in options]
c_link_args = ['-Wl,-fixup_chains', '-Wl,-adhoc_codesign']
cpp_link_args = ['-Wl,-fixup_chains', '-Wl,-adhoc_codesign']
X
