# iOS 27's volume for the Moto G05, made on Linux

Apple's files are the builder's own: from the restore image of iOS 27.0.1 (24A446, iPhone12,1), never in this repository, never in CI. What is here only reads and
changes them. `TOOLS` below is scion-kernel's `tools/ios27` (MIT-0), which found nearly everything that iOS 27 needs on a core without pointer
authentication; ElfariaKensington/a21s-ios27 did the same for another phone with Cortex-A55 cores. Here: what the MT6768 needs, and a way without a Mac.

| Step | What |
| --- | --- |
| `stage.py OS SYSTEM APP ROOT` | the files that this phone needs out of the three mounted images (apfs-fuse), about 10 GB; at the top: what stays out and why |
| `cache.sh STOCK OUT TOOLS PRIVATE` | the shared cache for Cortex-A55/A75 and a 13 MHz counter; must end in `FAILS 0` |
| `tune.sh ROOT TOOLS [DARWIN-HEADERS]` | programs without pointer authentication, launchd's jobs, settings (`tune.py`: Italian, no data migration, CoreAnimation by the CPU for now) |
| `mkhfs.py ROOT IMAGE --size MIB [--card] --also-dir CACHE=/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld,/System/Library/Caches/com.apple.dyld` | a journaled, case-sensitive HFS+ volume, 17 s; `--card`: inside a GPT, for QEMU |
| `pack.py IMAGE PARTS` | the volume in compressed parts, only the blocks in use, for `iosfile fill` on the phone (tools/iosfile) |

In QEMU, before any phone (`xnu27/mkadt.py --qemu --card CARD --cpus 4`, `tools/mkpayload.py`, `tools/qemu-sweet.py --card --quiet --cpus 4 --cpu cortex-a55,cntfrq=13000000
--fb 0x78200000,720,1604`): boot-args `rd=ufsroot0 ufsroot=ios27 ufsrw=1 sweetfb_noconsole=1`. `finger.py CARD new` before the start, then `finger.py CARD "swipe 360 1590
360 600 300"`. `hfsget.py CARD PATH` reads the volume meanwhile: `/private/var/mobile/Library/Logs/CrashReporter`. The kernel's log is in the last 4100 KiB of the partition.

A program that hangs or takes long: `qemu-sweet.py --ram /dev/shm/ram`, then `guestps.py /dev/shm/ram KERNEL_DIR SYMC SpringBoard` shows its threads' stacks (without a name: the
programs that run). `guestobj.py` counts the Objective-C objects of a class in it and shows one's words: which class drew this, does it have its picture.

`sign.py PROGRAM ENTITLEMENTS.plist IDENTIFIER` signs a test program that was linked on Linux, with entitlements. `webt/`: a page of our own in Safari (a small server and the program that opens
it; a job of the user "mobile" in launchd.plist, `ProcessType` Interactive); what the page finds out comes on the console as "WEBT: ...".

`sbfps/`: SpringBoard asks CoreAnimation for 15 to 30 pictures a second for much of its own motion; this library asks for 60 (after scion-kernel's docs/ios27/PACING.md).
Built with `cc -O2 -Wall -D_DARWIN_C_SOURCE -dynamiclib sbfps.c -install_name /usr/local/lib/sbfps.dylib`, put in by the boot-arg
`sweetinject=/usr/local/lib/sbfps.dylib,SpringBoard`; `sb_fps=0` turns it off. The Clock icon's second hand (10 a second, for ever) is left as it is.

`wallcolor/`: the wallpaper's still picture, which calls itself Display P3, goes to the screen with its numbers as they are, instead of being converted again at every
picture (2.7 ms of the G05's GPU). Built as sbfps, loaded by it; off with /private/var/sweet/wallcolor.off.

`posterscale/`: the live wallpaper (MercuryPosterExtension) with 60 % of the pixels and 30 pictures a second, whoever asks for them (its display link, or its layer's -setNeedsDisplay). Built as sbfps; boot-args `posterscale=`, `posterfps=`.

`sbquick/`: SpringBoard with less to do at each gesture: Control Centre, the widget page and the blurred backgrounds stay ready (after danstronics/ios27-s9plus-exynos, MIT). Needs Apple's
SDK: workflow progs27.yml. Loaded by sbfps.dylib; off with /private/var/sweet/sbquick.off (empty = all of it, or the letters of its parts, see the head of sbquick.m).

`phone.py PAYLOAD KERNEL OUT map|nomap ARGS...` makes the payload; with `connsys_step=17` in it (the radio) iOS's own Wi-Fi program is started too.

`ios27.sh` does it all on the phone, step by step: Apple's download and the volume out of it (`fromapple`), the 24 GB file (`tools/iosfile`), the start, the logs.

On the phone, after the volume is there (tools/iosfile): `iosfile get FILE logs.tar` after a start, `iosfile drop FILE PACKAGE` for new files. `drop/mkdrop.py TREE PACKAGE` makes the
package; `drop/sweet-drop.c` puts it in place at the next start, before the first daemon.
