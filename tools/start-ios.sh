#!/system/bin/sh
# ios-sweet: start iOS from Android with what every boot needs (2026-12-18), so nothing is forgotten:
#  - Android's panel at 60 Hz: our vsync locks to a 60 Hz panel (0191) and judders every ~5 s at 90 Hz (air_fetch46);
#  - the GPU at its top OPP (822 MHz), as every round since 0136;
#  - then go-ios.sh with the payload given.
# On the PC:  adb push tools/start-ios.sh /data/local/tmp/
#             adb shell "sh /data/local/tmp/start-ios.sh payload-metal26a-720sb.bin"
P="$1"
if [ -z "$P" ]; then
	echo "start-ios: which payload? e.g. sh /data/local/tmp/start-ios.sh payload-metal26a-720sb.bin"
	exit 1
fi
if [ ! -f "/data/local/tmp/$P" ] && [ ! -f "$P" ]; then
	echo "start-ios: $P is not in /data/local/tmp (adb push it first)"
	exit 1
fi
settings put system peak_refresh_rate 60.0
settings put system min_refresh_rate 60.0
echo "start-ios: refresh rate now $(settings get system peak_refresh_rate) / $(settings get system min_refresh_rate)"
sleep 2
echo 0 > /proc/gpufreqv2/fix_target_opp_index || echo "start-ios: the GPU OPP could not be set (go on anyway)"
exec sh /data/local/tmp/go-ios.sh "$P"
