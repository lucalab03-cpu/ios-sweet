#!/bin/sh
# scion.sh OUT: scion-kernel at the commit of scion.env with scion-v7.patch (Bifrost v7, the Mali-G52 of the G05) and scion-front.patch
# (its Metal frontend's later changes), into OUT.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
. "$HERE/scion.env"
[ ! -e "$1" ] || { echo "$1 exists" >&2; exit 1; }
git init -q "$1"
git -C "$1" fetch -q --depth 1 --filter=blob:none https://github.com/Scion-Project/scion-kernel "$SCION_COMMIT"
git -C "$1" sparse-checkout set mali-metal native-metal tools/mesa tools/ios27/mesa-ios tools/ios27/metal tools/ios27/metal2
git -C "$1" checkout -q FETCH_HEAD
git -C "$1" apply --whitespace=nowarn "$HERE/scion-v7.patch"
git -C "$1" apply --whitespace=nowarn "$HERE/scion-front.patch"
