#!/bin/sh
# telephonyd for iOS 27 (needs a Mac: Apple's iOS SDK): build-mac.sh OUT
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"
xcrun --sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -O2 -Wall -fobjc-arc -DOS_OBJECT_USE_OBJC=0 -framework Foundation -framework CoreTelephony \
	-o "$1/telephonyd" "$HERE/telephonyd.m"
strip -x "$1/telephonyd"
codesign -f -s - "$1/telephonyd"
otool -L "$1/telephonyd"
