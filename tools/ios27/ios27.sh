#!/system/bin/sh
# ios27.sh: iOS 27 on the Moto G05 as one file of Android's (tools/iosfile, tools/ios27/fromapple), step by step. In Android, as root, from the
# folder that holds fromapple, iosfile, ios27.rec and the payload. What it says is for the phone's owner, in Italian.
#
#   sh ios27.sh scarica    Apple's restore image, and the volume put together of it (ios27.img): in the background, can be gone on with
#   sh ios27.sh stato      how far that is
#   sh ios27.sh metti      the 24 GB file made, and the volume written into it, checked; then ios27.img is no longer needed
#   sh ios27.sh avvia [PAYLOAD]   the file's place into a copy of the payload, then iOS 27 starts
#   sh ios27.sh log        after a start: iOS 27's logs, in ios27-log.tar
#   sh ios27.sh togli si   the 24 GB file and ios27.img deleted
URL=https://updates.cdn-apple.com/2026FallFCS/0ff99efa-0099-463a-85d0-8d0c83b3a7a1/iPhone12,1_27.0.1_24A446_Restore.ipsw
MIB=24064 # the volume's 24000 and the kernel's log
cd "$(dirname "$0")" || exit 1
HERE=$(pwd)
FILE=$HERE/ios27.file
no() { echo "ios27: $*"; exit 1; }
[ "$(id -u)" = 0 ] || no "serve root: prima 'adb root'"
running() { [ -f scarica.pid ] && grep -aq fromapple "/proc/$(cat scarica.pid)/cmdline" 2>/dev/null; }

case "$1" in
scarica)
	running && no "sta gia' scaricando: 'sh ios27.sh stato'"
	[ -f ios27.rec ] || no "manca ios27.rec"
	[ -f fatto ] && no "gia' scaricato e controllato: ora 'sh ios27.sh metti'"
	FREE=$(df -k . | awk 'NR == 2 { print int($4 / 1048576) }')
	[ "$FREE" -ge 50 ] || [ -f ios27.img ] || no "servono 50 GB liberi, ce ne sono $FREE"
	chmod 755 fromapple iosfile
	{ echo ios27 > /sys/power/wake_lock; } 2>/dev/null
	setsid nohup ./fromapple follow "${IOS27_URL:-$URL}" ios27.rec ios27.img > scarica.log 2>&1 < /dev/null &
	echo $! > scarica.pid
	echo "ios27: scarico circa 10 GB da Apple. Tieni il telefono in carica e con il Wi-Fi; per sapere a che punto e': sh $HERE/ios27.sh stato"
	;;
stato)
	tail -n 3 scarica.log 2>/dev/null || no "non e' ancora partito"
	if grep -q "^done and checked" scarica.log; then
		touch fatto
		{ echo ios27 > /sys/power/wake_unlock; } 2>/dev/null
		echo "ios27: FINITO e controllato. Ora: sh $HERE/ios27.sh metti"
	elif running; then
		echo "ios27: sta lavorando."
	else
		{ echo ios27 > /sys/power/wake_unlock; } 2>/dev/null
		echo "ios27: si e' FERMATO. Rilancia 'sh $HERE/ios27.sh scarica': riprende da dove era."
	fi
	;;
metti)
	[ -f fatto ] || no "prima 'scarica', finche' 'stato' dice FINITO"
	if [ -e "$FILE" ]; then
		echo "ios27: il file c'e' gia': lo riempio di nuovo"
	else
		./iosfile make "$FILE" $MIB || no "file NON creato"
	fi
	./iosfile fill "$FILE" ios27.img || no "NON riempito: mandami queste righe"
	./iosfile check "$FILE" || no "il controllo NON va: mandami queste righe"
	echo "ios27: PRONTO."
	;;
avvia)
	P=${2:-payload-ios27.bin}
	[ -f "$P" ] || no "manca $P"
	cp "$P" /data/local/tmp/ios27-start.bin || no "nessun posto per la copia"
	./iosfile put "$FILE" /data/local/tmp/ios27-start.bin || no "NON avviato: mandami queste righe"
	sync
	exec sh /data/local/tmp/start-ios.sh ios27-start.bin
	;;
log)
	rm -f ios27-log.tar
	./iosfile get "$FILE" ios27-log.tar || no "mandami queste righe"
	ls -l ios27-log.tar
	;;
togli)
	[ "$2" = si ] || no "cancella iOS 27 dal telefono: 'sh ios27.sh togli si'"
	running && kill "$(cat scarica.pid)"
	rm -f "$FILE" ios27.img fatto scarica.log scarica.pid
	echo "ios27: tolto. $(df -h /data | tail -n 1)"
	;;
*)
	no "scarica | stato | metti | avvia | log | togli"
	;;
esac
