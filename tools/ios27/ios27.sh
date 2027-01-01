#!/system/bin/sh
# ios27.sh: iOS 27 on the Moto G05 as one file of Android's (tools/iosfile, tools/ios27/fromapple), step by step. In Android, as root, from the
# folder that holds fromapple, iosfile, ios27.rec and the payload. What it says is for the phone's owner, in Italian.
#
#   sh ios27.sh scarica    Apple's restore image, and the volume put together of it (ios27.img): in the background, can be gone on with
#   sh ios27.sh stato      how far that is
#   sh ios27.sh metti      the 24 GB file made, and the volume written into it, checked; then ios27.img is no longer needed
#   sh ios27.sh avvia [PAYLOAD]   the file's place into a copy of the payload, then iOS 27 starts (one with connsys_step=: with its Wi-Fi, see radio);
#                          before that, the words of correzioni.txt and the files of novita.pkg go into the volume, if they are not there yet
#   sh ios27.sh correggi [togli]  only that; "togli" puts the old words back
#   sh ios27.sh log        after a start: iOS 27's logs, in ios27-log.tar; and Android's Wi-Fi and Bluetooth on again, if "avvia" switched them off
#   sh ios27.sh registro   after a start with sweetoslog=1: what iOS's programs said (logd's store), in ios27-registro.tgz; read with logarchive.py's tools
#   sh ios27.sh togli si   the 24 GB file and ios27.img deleted
URL=https://updates.cdn-apple.com/2026FallFCS/0ff99efa-0099-463a-85d0-8d0c83b3a7a1/iPhone12,1_27.0.1_24A446_Restore.ipsw
MIB=24064 # the volume's 24000 and the kernel's log
cd "$(dirname "$0")" || exit 1
HERE=$(pwd)
FILE=$HERE/ios27.file
no() { echo "ios27: $*"; exit 1; }
[ "$(id -u)" = 0 ] || no "serve root: prima 'adb root'"
running() { [ -f scarica.pid ] && grep -aq fromapple "/proc/$(cat scarica.pid)/cmdline" 2>/dev/null; }

# Fixes of a few instructions, without another 10 GB: correzioni.txt, a line for each, "/IOS/PATH OFFSET OLD NEW [OFFSET OLD NEW...]" (iosfile poke).
# With "togli" the old and the new words change places.
words() {
	[ -f correzioni.txt ] || return 0
	LIST=
	while read -r LINE; do
		case "$LINE" in "" | \#*) continue ;; esac
		set -- $LINE
		LIST="$LIST $1"
		shift
		while [ $# -ge 3 ]; do
			if [ "$BACK" = togli ]; then LIST="$LIST $1 $3 $2"; else LIST="$LIST $1 $2 $3"; fi
			shift 3
		done
	done < correzioni.txt
	chmod 755 iosfile
	./iosfile poke "$FILE" $LIST < /dev/null > parole.txt 2>&1 || { tail -n 20 parole.txt; return 1; }
	tail -n 1 parole.txt
}

# A payload whose kernel brings the Wi-Fi up (connsys_step=): the radio's memory has to be where the payload says, and Android has to let go of the
# radio, which iOS powers up from nothing.
radio() {
	grep -aq ' connsys_emi=0xbf000000,0x400000 connsys_dma=0xbe000000,0x410000' "$1" || no "nel payload gli indirizzi della radio non sono quelli di questo telefono"
	for R in bf000000-bf3fffff be000000-be40ffff; do
		grep -q "$R : reserved" /proc/iomem || no "la memoria della radio non e' a $R: mandami 'grep reserved /proc/iomem'"
	done
	# what was on, for the way back (radio_back)
	[ -f radio.era ] || echo "$(settings get global wifi_on) $(settings get global bluetooth_on)" > radio.era
	svc wifi disable
	svc bluetooth disable
	echo "ios27: Wi-Fi e Bluetooth di Android spenti, aspetto dieci secondi"
	sleep 10
}

# Back in Android: its Wi-Fi and Bluetooth as they were before "avvia" switched them off
radio_back() {
	[ -f radio.era ] || return 0
	read -r W B < radio.era
	case "$W" in 0 | null) ;; *) svc wifi enable ;; esac
	case "$B" in 0 | null) ;; *) svc bluetooth enable ;; esac
	rm -f radio.era
	echo "ios27: Wi-Fi e Bluetooth di Android di nuovo come prima"
}

# New files for iOS, which it takes as it starts: those of novita.pkg (tools/ios27/drop/mkdrop.py), if it is here, and for a payload with Wi-Fi the
# radio's firmware, this phone's own, from Android's vendor partition. One package, because the volume has room for one; the same files make the
# same package, and iOS takes it once.
news() {
	P=$1
	set --
	if [ -f novita.pkg ]; then set -- +novita.pkg; fi
	if grep -aq ' connsys_step=' "$P"; then
		for F in soc1_0_ram_mcu_1a_1_hdr.bin soc1_0_patch_mcu_1a_1_hdr.bin soc1_0_ram_bt_1a_1_hdr.bin soc1_0_ram_wifi_1a_1_hdr.bin WIFI_RAM_CODE_soc1_0_1a_1.bin; do
			[ -f "/vendor/firmware/$F" ] || no "manca il firmware $F"
			set -- "$@" "/private/var/sweet/wifi/$F=/vendor/firmware/$F"
		done
	fi
	[ $# -gt 0 ] || return 0
	rm -f insieme.pkg
	./iosfile pack insieme.pkg "$@" || no "file nuovi NON pronti, NON avviato: mandami queste righe"
	./iosfile drop "$FILE" insieme.pkg || no "file nuovi NON copiati, NON avviato: mandami queste righe"
}

# The last words of iOS's kernel (0227): what it had said when the phone started again lies where Android keeps its own, until the next start. A file for each end.
last_words() {
	for f in /sys/fs/pstore/console-ramoops-0 /sys/fs/pstore/console-ramoops; do
		[ -f "$f" ] && grep -aq 'SWEET ' "$f" 2>/dev/null || continue
		s=$(cksum < "$f" | cut -d' ' -f1)
		[ -f "ultime-$s.txt" ] || cat "$f" > "ultime-$s.txt"
		return 0
	done
}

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
	last_words
	words || no "correzioni NON messe, NON avviato: mandami queste righe"
	news "$P"
	if grep -aq ' connsys_step=' "$P"; then radio "$P"; fi
	cp "$P" /data/local/tmp/ios27-start.bin || no "nessun posto per la copia"
	./iosfile put "$FILE" /data/local/tmp/ios27-start.bin || no "NON avviato: mandami queste righe"
	sync
	exec sh /data/local/tmp/start-ios.sh ios27-start.bin
	;;
correggi)
	BACK=$2
	words || no "NON messe: mandami queste righe"
	sync
	;;
log)
	radio_back
	rm -f ios27-log.tar
	# iosfile's own list, the Metal driver's text (how long each step of a picture takes) and its lists of the pipelines made
	./iosfile get "$FILE" ios27-log.tar /private/var/mobile/Library/Logs /private/var/root/Library/Logs /private/var/logs /private/var/log \
		/private/var/tmp /private/var/sweet /private/var/db/PanicReporter /Library/Logs /private/var/local/mtl2.log \
		/private/var/local/m2v-cache/u501/pipelines.log /private/var/local/m2v-cache/u276/pipelines.log \
		/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache || no "mandami queste righe"
	# with it the last words (as they are now, too) and why the phone started again, in one file
	last_words
	getprop persist.sys.boot.reason.history > riavvii.txt
	mv ios27-log.tar iosfile.tar
	tar -cf ios27-log.tar iosfile.tar riavvii.txt $(ls -t ultime-*.txt 2>/dev/null | head -n 4) && rm -f iosfile.tar || mv iosfile.tar ios27-log.tar
	ls -l ios27-log.tar
	;;
registro)
	radio_back
	rm -f ios27-registro.tar
	./iosfile get "$FILE" ios27-registro.tar /private/var/db/diagnostics /private/var/mobile/Library/Logs/mobileactivationd \
		/private/var/log/com.apple.xpc.launchd || no "mandami queste righe"
	# the store keeps weeks: only the newest pieces
	rm -rf registro && mkdir registro && tar -xf ios27-registro.tar -C registro || no "mandami queste righe"
	for D in Persist Special HighVolume Signpost; do
		ls -t "registro/private/var/db/diagnostics/$D" 2>/dev/null | tail -n +17 | while read -r F; do rm -f "registro/private/var/db/diagnostics/$D/$F"; done
	done
	rm -f ios27-registro.tar
	tar -czf ios27-registro.tgz -C registro . && rm -rf registro || no "mandami queste righe"
	ls -l ios27-registro.tgz
	;;
togli)
	[ "$2" = si ] || no "cancella iOS 27 dal telefono: 'sh ios27.sh togli si'"
	running && kill "$(cat scarica.pid)"
	rm -f "$FILE" ios27.img fatto scarica.log scarica.pid
	echo "ios27: tolto. $(df -h /data | tail -n 1)"
	;;
*)
	no "scarica | stato | metti | avvia | correggi | log | registro | togli"
	;;
esac
