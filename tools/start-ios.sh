#!/system/bin/sh
# ios-sweet: start iOS from Android with what every boot needs (2026-12-18), so nothing is forgotten:
#  - Android's panel at 60 Hz: our vsync locks to a 60 Hz panel (0191) and judders every ~5 s at 90 Hz (air_fetch46);
#  - the GPU at its top OPP (823 MHz), as every round since 0136, checked before the jump (2026-12-24: twice, on 05/12 and
#    on 24/12, Android had it at 299 MHz at the jump; iOS then runs it at 364 MHz for the whole boot, late at every
#    refresh). Kernels from payload-metal50 on raise it by themselves (0226): they are started all the same, the older
#    ones only with a second argument "anyway";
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

# The GPU's clock as Android has it, in MHz: "[GPU-OPP]       Index: 0, Freq: 823000, Volt: ..."
G="${GPUFREQV2:-/proc/gpufreqv2}"
gpu_mhz() {
	sed -n 's/^\[GPU-OPP\].*Freq: \([0-9]*\)[0-9][0-9][0-9],.*/\1/p' "$G/gpufreq_status"
}
input keyevent KEYCODE_WAKEUP
GOOD=0
TRY=0
while [ $TRY -lt 12 ]; do
	echo 0 > "$G/fix_target_opp_index"
	sleep 1
	MHZ=$(gpu_mhz)
	[ -z "$MHZ" ] && break
	if [ "$MHZ" -ge 780 ]; then
		GOOD=$((GOOD + 1))
		# three seconds in a row, so that it is not just passing through
		[ $GOOD -ge 3 ] && break
	else
		GOOD=0
	fi
	TRY=$((TRY + 1))
done
if [ -z "$MHZ" ]; then
	echo "start-ios: the GPU's clock cannot be read (go on anyway)"
elif [ $GOOD -ge 3 ]; then
	echo "start-ios: GPU at $MHZ MHz: good"
else
	echo "start-ios: the GPU stays at $MHZ MHz instead of 823."
	cat "$G/fix_target_opp_index" "$G/gpufreq_status" "$G/limit_table"
	case "$P" in
	*metal[1-4][0-9]*) RAISES=no ;;
	*) RAISES=yes; echo "start-ios: this kernel raises it by itself (0226): starting. Tell Claude about these lines." ;;
	esac
	if [ $RAISES = no ] && [ "$2" != "anyway" ]; then
		echo "start-ios: NOT started: iOS would be slow for the whole boot. Copy these lines for Claude, restart Android and try again,"
		echo "start-ios: or add the word anyway at the end of the command to start all the same."
		exit 1
	fi
fi
exec sh /data/local/tmp/go-ios.sh "$P"
