#!/bin/bash
# The iOS 27 kernel for the Moto G05 (lamu), on a Mac (.github/workflows/xnu27.yml; the pins and the reasons are in README.md):
#   build.sh DIR        DIR is made once and used again: only what changed is compiled
# DIR/dxb is blacktop's darwin-xnu-build, DIR/dxb/xnu the kernel's tree: Scion-Project/xnu + the files of scion-kernel that tree takes +
# lamu.patch. No Kernel Debug Kit and no Apple file from elsewhere: the Mac's own Xcode, and the tree's stand-in headers.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
DIR=${1:?usage: build.sh DIR}
. "$HERE/pins"
mkdir -p "$DIR"
DIR=$(cd "$DIR" && pwd)
DXB=$DIR/dxb

fetch() { # DIRECTORY URL COMMIT
	[ "$(git -C "$1" rev-parse HEAD 2>/dev/null)" = "$3" ] && return
	rm -rf "$1"
	git init -q "$1"
	git -C "$1" fetch -q --depth 1 "$2" "$3"
	git -C "$1" checkout -q FETCH_HEAD
}

fetch "$DIR/fork" "$FORK_REPO" "$FORK_SHA"
fetch "$DIR/scion" "$SCION_REPO" "$SCION_SHA"

if [ "$(cat "$DXB/.pin" 2>/dev/null)" != "$DXB_SHA $FORK_SHA" ]; then
	rm -rf "$DXB"
	fetch "$DXB" "$DXB_REPO" "$DXB_SHA"
	# as scion-kernel's tools/ios27/dxb-common.sh does: libfirehose_kernel for plain arm64
	python3 - "$DXB/build.sh" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
text = path.read_text()
old = 'ARCHS="x86_64 arm64e" VALID_ARCHS="x86_64 arm64e"'
assert text.count(old) == 1, 'darwin-xnu-build firehose line changed'
text = text.replace(old, 'ARCHS="arm64" VALID_ARCHS="arm64" OTHER_CFLAGS="-mkernel -nostdinc -Wno-packed -mcpu=cortex-a55"')
text = text.replace('make install -j8 ', 'make install -j4 ')   # what dxb-ios.patch expects; XNU_JOBS says how many
assert text.count('\n    patches\n') == 1
path.write_text(text.replace('\n    patches\n', '\n'))
PY
	patch -s -p1 -d "$DXB" < "$DIR/scion/tools/ios27/dxb-ios.patch"
	echo "$DXB_SHA $FORK_SHA" > "$DXB/.pin"
fi

# The tree is made in a directory of its own; only the files that differ go into the one make knows (their time is what make looks at).
TREE=$DIR/tree
rm -rf "$TREE"
mkdir "$TREE"
cp -R "$DIR/fork/" "$TREE/"
rm -rf "$TREE/.git"
patch -s -p1 -d "$TREE" < "$HERE/lamu.patch"
grep -v '^#' "$DIR/scion/profiles/ios-27.copy" | while read -r src dst _; do
	[ -n "$src" ] || continue
	mkdir -p "$(dirname "$TREE/$dst")"
	cp "$DIR/scion/$src" "$TREE/$dst"
done
patch -s -p1 -d "$TREE" < "$HERE/scion.patch"       # what scion-kernel mended after SCION_SHA
python3 "$DIR/scion/tools/fork-conf-files.py" "$DIR/scion/profiles/ios-27.copy" "$TREE" | tail -1
python3 "$HERE/sync.py" "$TREE" "$DXB/xnu"
rm -rf "$TREE"

export KDKROOT=$DIR/no-kdk
mkdir -p "$KDKROOT"
export MACOS_VERSION=26.5 KERNEL_CONFIG=DEVELOPMENT ARCH_CONFIG=ARM64 MACHINE_CONFIG=LAMU
export RC_DARWIN_KERNEL_VERSION=25.5.0
export XNU_FIREHOSE_IOS=$DIR/scion/tools/ios27/firehose-ios.py XNU_JOBS=${XNU_JOBS:-$(sysctl -n hw.logicalcpu)}
export MAKEFLAGS=-k          # one run tells every error
OBJ=$DXB/build/xnu-ios.obj/DEVELOPMENT_ARM64_LAMU
rm -f "$OBJ/mach.development.lamu"
cd "$DXB"
bash build.sh || echo "build.sh ended with $?"
if [ ! -f "$OBJ/mach.development.lamu" ]; then
	echo "== AGAIN, ONE FILE AT A TIME"        # only what failed is compiled again; several at once write into each other's lines
	XNU_JOBS=1 bash build.sh || echo "build.sh ended with $?"
fi
ls -la "$OBJ"/mach.development.lamu
