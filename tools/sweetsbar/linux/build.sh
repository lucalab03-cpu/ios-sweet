#!/bin/sh
# sweetsbar.dylib built on Linux, for when GitHub has no Mac free (2026-12-23: none for hours). Another small library of
# ours too (tools/sweetexc), when its source is named.
#
#   build.sh DARWIN-HEADERS OUT.dylib [SOURCE.c]
#   PROGRAM=1 build.sh DARWIN-HEADERS OUT SOURCE.c          a program instead of a library (round 91: tools/sweetboot)
#
# DARWIN-HEADERS: lib/libc/include/any-macos-any of the Zig compiler (PyPI: ziglang 0.13.0), Apple's open-source libc,
# dispatch and objc headers. CoreFoundation's few calls are declared beside this script. Needs clang and lld 18 (CLANG,
# LD64, NM name them). The stubs the linker reads are written here from the object's own undefined symbols: a symbol that
# is none of the libraries' below stops the build.
set -eu
HEADERS=$1 OUT=$2
HERE=$(cd "$(dirname "$0")" && pwd)
SOURCE=${3:-$HERE/../sweetsbar.c}
NAME=$(basename "$SOURCE" .c)
CLANG=${CLANG:-clang-18} LD64=${LD64:-ld64.lld-18} NM=${NM:-llvm-nm-18}
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

"$CLANG" -target arm64-apple-ios16.0 -isystem "$HEADERS" -I"$HERE" -O1 -Wall -Werror -Wno-missing-sysroot -fblocks \
	-c "$SOURCE" -o "$TMP/$NAME.o"

"$NM" -u "$TMP/$NAME.o" | awk '{ print $NF }' | sort -u > "$TMP/wanted"
grep -E '^_k?CF' "$TMP/wanted" > "$TMP/CoreFoundation" || true
grep -E '^__?(objc_|class_|method_|object_|sel_|imp_|ivar_)' "$TMP/wanted" > "$TMP/objc" || true
grep -vxF -f "$TMP/CoreFoundation" -f "$TMP/objc" "$TMP/wanted" > "$TMP/System" || true
# libSystem's: the names must be in Zig's own copy of its stub
SYSTEM=$(dirname "$HEADERS")/../darwin/libSystem.tbd
while read -r name; do
	grep -qE "(^|[^A-Za-z0-9_])$name([^A-Za-z0-9_]|\$)" "$SYSTEM" || { echo "not in libSystem: $name" >&2; exit 1; }
done < "$TMP/System"

stub()		# FILE INSTALL-NAME
{
	{
		echo '--- !tapi-tbd'
		echo 'tbd-version: 4'
		echo 'targets: [ arm64-ios ]'
		echo "install-name: '$2'"
		echo 'exports:'
		echo '  - targets: [ arm64-ios ]'
		printf '    symbols: [ %s ]\n' "$(paste -sd, "$TMP/$1")"
		echo '...'
	} > "$TMP/$1.tbd"
}
stub CoreFoundation /System/Library/Frameworks/CoreFoundation.framework/CoreFoundation
stub objc /usr/lib/libobjc.A.dylib
stub System /usr/lib/libSystem.B.dylib

if [ -n "${PROGRAM:-}" ]; then
	set -- -execute -pie -e _main
else
	set -- -dylib -install_name "/usr/local/lib/$NAME.dylib"
fi
# chained fixups, as Apple's linker makes for iOS 16 (the older form needs dyld_stub_binder)
"$LD64" -arch arm64 -platform_version ios 16.0 16.0 "$@" -fixup_chains -adhoc_codesign \
	-o "$OUT" "$TMP/$NAME.o" "$TMP/CoreFoundation.tbd" "$TMP/objc.tbd" "$TMP/System.tbd"
