#!/bin/sh
# usage: make-fix47.sh [OUTDIR] -> drop-fix47.zip
# fix47 (payload-fix42; libraries unchanged = drop-fix46's, sweetstack = drop-fix43's): back to OpenGL ES after metal1
# (/var/sweet/gl again), and a named profile of what a SUBMIT costs on the render thread (fix46: ~0.29 ms each, ~40 a
# heavy widgets-page frame): sweetstack prof of backboardd's display thread 90 s after sweetroot, 2400 samples 25 ms
# apart; libOSMesa's offsets are named afterwards by .github/workflows/symbolize.yml from mesa-ios run 46678969814's
# artifact (the build on the phone). glargs: fix46's glcause=1 and glchain=1 (the jc lines, with "by <GL call>").
set -e
OUT=${1:-out}
D=$OUT/drop-fix47
rm -rf "$D" "$OUT/drop-fix47.zip"
mkdir -p "$D/var/sweet"
: > "$D/var/sweet/gl"
printf 'apply\nrun /usr/local/bin/sweetstack prof 90 2400 25 backboardd.orig com.apple.coreanimation.display.primary\n' > "$D/var/sweet/root.cmd"
printf 'glwait=0 glstats=1 touch_lat=1 glcause=1 glchain=1\n' > "$D/var/sweet/glargs"
(cd "$D" && zip -q -r ../drop-fix47.zip . && find . -type f | sort)
ls -l "$OUT/drop-fix47.zip"
