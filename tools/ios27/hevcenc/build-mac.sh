#!/bin/sh
# hevcenc/build-mac.sh OUT     iOS 27 has no HEVC encoder without Apple's hardware, so every HEIC picture it writes fails: the wallpaper gallery's
# previews (PosterBoard) and the widgets' icons (chronod). This makes scion-kernel's software one (MIT-0; docs/ios27/HEVC-ENCODE.md there; the coder is
# kvazaar, BSD-3-Clause) with Xcode's SDK: OUT/hevcenc27.dylib, put into videocodecd by the kernel (boot-args sweetinject=..., hevcenc=1), and its probe.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"; OUT=$(cd "$1" && pwd)
. "$HERE/../metal/scion.env"
S=$(mktemp -d)/scion
git init -q "$S"
git -C "$S" fetch -q --depth 1 --filter=blob:none https://github.com/Scion-Project/scion-kernel "$SCION_COMMIT"
git -C "$S" sparse-checkout set tools/ios27/hevcenc userland/src
git -C "$S" checkout -q FETCH_HEAD
sh "$S/tools/ios27/hevcenc/build.sh" "$OUT"
rm -rf "$OUT/kvazaar-ios"
ls -l "$OUT"
