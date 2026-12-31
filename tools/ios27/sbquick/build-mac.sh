#!/bin/sh
# sbquick.dylib for iOS 27 (needs a Mac: Apple's iOS SDK): build-mac.sh OUT
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -O2 -Wall -Wno-unused-parameter -fobjc-arc -dynamiclib -install_name /usr/local/lib/sbquick.dylib \
	-framework Foundation -framework UIKit -framework QuartzCore -framework CoreGraphics -o "$1/sbquick.dylib" "$HERE/sbquick.m"
strip -x "$1/sbquick.dylib"
codesign -f -s - "$1/sbquick.dylib"
otool -L "$1/sbquick.dylib"
