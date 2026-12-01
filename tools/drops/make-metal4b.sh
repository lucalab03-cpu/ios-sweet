#!/bin/sh
# usage: make-metal4b.sh [OUTDIR] -> drop-metal4b.zip
# metal4b (payload-metal4, no libraries): Reduce Transparency on without Settings (Accessibility crashes it): the
# preference libAccessibility reads (com.apple.Accessibility EnhancedBackgroundContrastEnabled), written before
# SpringBoard and backboardd start. Replaces the whole com.apple.Accessibility.plist (no other setting was made).
# Off again: the same file with <false/>.
set -e
OUT=${1:-out}
D=$OUT/drop-metal4b
rm -rf "$D" "$OUT/drop-metal4b.zip"
mkdir -p "$D/var/mobile/Library/Preferences"
cat > "$D/var/mobile/Library/Preferences/com.apple.Accessibility.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>EnhancedBackgroundContrastEnabled</key>
	<true/>
</dict>
</plist>
PLIST
chmod 644 "$D/var/mobile/Library/Preferences/com.apple.Accessibility.plist"
(cd "$D" && zip -q -r ../drop-metal4b.zip .)
ls -l "$OUT/drop-metal4b.zip"
