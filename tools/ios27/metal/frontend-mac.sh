#!/bin/sh
# SweetMTLDriver.bundle for iOS 27 without its driver (needs a Mac: the iOS SDK and Metal's compiler): the Metal frontend of
# scion-kernel (tools/ios27/metal2) with the switch that opens libmali_metal.dylib beside it (mali-dylib.sh makes that one on
# Linux), and its tests. After scion-kernel's mk-bundle27.sh with NATIVE_DRIVER=pvr: no metal2vulkan, no PanVK; a process whose
# driver is refused has no Metal device.
#
#   frontend-mac.sh SCION OUT
#
# The bundle and its class carry the names this port's kernel publishes (iokit/Kernel/arm/SweetAccel.cpp).
set -eu
SCION=$(cd "$1" && pwd)
mkdir -p "$2"
OUT=$(cd "$2" && pwd)
HERE=$(cd "$(dirname "$0")" && pwd)
CC="xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0"
W=$OUT/work B=$OUT/stage/SweetMTLDriver.bundle
rm -rf "$W" "$OUT/stage" "$OUT/symbols"
mkdir -p "$W/tools/ios27" "$B" "$OUT/symbols"
cp -R "$SCION/tools/ios27/metal2" "$W/tools/ios27/"
M2=$W/tools/ios27/metal2

# a Metal source as bytes in a header: FILE ARRAY
shader() {
	xcrun -sdk iphoneos metal -mios-version-min=16.0 -c "$M2/$1.metal" -o "$W/$1.air"
	xcrun -sdk iphoneos metallib "$W/$1.air" -o "$W/$1.metallib"
	{ echo "static const unsigned char $2[] = {"; xxd -i < "$W/$1.metallib"; echo "};"; } > "$M2/$1.inc"
}
shader TurnShaders sweet_turn_metallib
shader YCbCrProbe sweet_ycc_probe_metallib
shader FetchProbe sweet_fetch_probe_metallib

python3 "$SCION/tools/ios27/metal/gen-native-dispatch.py" "$M2/bridge/NativeMetalObjects.h" "$M2"
python3 "$SCION/tools/ios27/metal/gen-no-bridge.py" "$M2/bridge/NativeMetalObjects.h" "$W/no-bridge.c"
$CC -std=c11 -O2 -g -Wall -Werror '-DNMD_LIBRARY_NAME="libmali_metal.dylib"' "-I$M2" -c "$M2/NativeMetalDispatch.c" -o "$W/dispatch.o"
$CC -std=c11 -O2 -g -Wall -Werror "-I$M2/bridge" -c "$W/no-bridge.c" -o "$W/no-bridge.o"
for f in HotMetal2 NativeBridgeMetalFrontend; do
	$CC -x objective-c++ -std=c++17 -fobjc-arc -O2 -g -Wall -Wno-deprecated-declarations -Wno-unused-function -DHotMTL2Device=SweetMTLDevice \
		-c "$M2/$f.mm" -o "$W/$f.o" > "$W/$f.log" 2>&1 || { grep -E "error" -A4 "$W/$f.log" | head -120; exit 1; }
	grep -E "warning:" "$W/$f.log" | sort | uniq -c | sort -rn | head -20 || true
done
$CC -bundle -o "$B/SweetMTLDriver" "$W/HotMetal2.o" "$W/NativeBridgeMetalFrontend.o" "$W/dispatch.o" "$W/no-bridge.o" -Wl,-dead_strip -lc++ \
	-framework Foundation -framework Metal -framework IOSurface -framework IOKit -framework CoreFoundation
cp "$B/SweetMTLDriver" "$OUT/symbols/SweetMTLDriver"
strip -x "$B/SweetMTLDriver"
sed -e 's/com.starbite.StarbiteMetal/sweet.SweetMTLDriver/' -e 's/StarbiteMetal/SweetMTLDriver/' -e 's/HotMTL2Device/SweetMTLDevice/' \
	"$SCION/tools/ios27/metal2/Info.plist" > "$B/Info.plist"
plutil -lint "$B/Info.plist"
codesign -f -s - "$B/SweetMTLDriver"

sed -e 's,/System/Library/Extensions/StarbiteMetal.bundle/StarbiteMetal,/System/Library/Extensions/SweetMTLDriver.bundle/SweetMTLDriver,' \
	-e 's/HotMTL2Device/SweetMTLDevice/g' -e 's/StarbiteMali/SweetMali/g' "$SCION/tools/ios27/metal/mtl27test.m" > "$W/mtl27test.m"
$CC -O2 -fobjc-arc -Wno-deprecated-declarations "$W/mtl27test.m" -framework Foundation -framework Metal -framework IOSurface -framework IOKit \
	-framework CoreGraphics -o "$OUT/stage/mtl27test"
# the 3D test of the iOS 16 driver
$CC -O2 -fobjc-arc "$HERE/../../metal2/mtltest3d.m" -framework Foundation -framework CoreFoundation -framework IOSurface -framework CoreGraphics \
	-framework CoreImage -framework Metal -o "$OUT/stage/mtltest3d"
xcrun -sdk iphoneos metal -std=ios-metal2.4 -mios-version-min=16.0 -c "$HERE/../../metal2/mtltest3d.metal" -o "$W/mtltest3d.air"
xcrun -sdk iphoneos metallib "$W/mtltest3d.air" -o "$OUT/stage/mtltest3d.metallib"
strip -x "$OUT/stage/mtl27test" "$OUT/stage/mtltest3d"
codesign -f -s - "$OUT/stage/mtl27test" "$OUT/stage/mtltest3d"
find "$OUT/stage" -type f -exec ls -l {} \;
