# The iOS 27 kernel for the Moto G05 (lamu)

iOS 27's programs on the Moto G05 need a newer kernel than iOS 16's (`xnu/`, xnu-8796). Apple has published no source for iOS 27's own; what
runs iOS 27 on other phones is xnu-12377.121.6 (iOS 26) with Darwin 27's new system calls. This directory makes that one for this phone.

- **Base**: `Scion-Project/xnu`, branch scion/xnu-12377 (APSL-2.0). Its machine layer for phones that are not Apple's comes from this project
  (our patches 0003-0081, for the Redmi "sweet"), carried to the new kernel and grown for the Galaxy S9 and the Pixel 10. The files that
  tree takes from `Scion-Project/scion-kernel` (`profiles/ios-27.copy`) come with it. Commits: `pins`.
- **Ours**: `lamu.patch` on top of it: the board LAMU (the MT6768's facts, `pexpert/pexpert/arm64/SWEET.h`), and this phone's drivers from
  the iOS 16 kernel: storage (`bsd/dev/sweet_ufs.c`: the eMMC), keys and power chip, touch, GPU (`sweet_mali.c`, `SweetMali.cpp`,
  `SweetAccel.cpp`), the display (`iokit/Kernel/arm/SweetFramebufferLamu.h`, since 25/12: pictures shown when the GPU is done with
  them, by switching the panel's frames, 0140-0216), the counters and switches around them; 0227 (a start that stands still);
  0228 (one at a time on the power chip's bus). Since 25/12 evening also the interface on the two Cortex-A75s (0215, 0216;
  here the switch is `sweetclass=N`, because `sweetfast=` is this tree's map of the fast cores;
  the two cores are that map's first two, so `sweetfast=0xc` tries it all in a QEMU with 4 processors), whom a late picture waited for
  (0224: "SWEET LATE", also for the first picture after a finger) and who uses the processors (`bsd/dev/lamu_top.c`: "SWEET TOP").
  0229: the cores' own bus (CCIPLL) from the 855 MHz that Android leaves to the 1187 MHz that MediaTek's table has beside A75s at
  2 GHz, its voltages first (`sweetccimhz=N`, 1014 to 1187; 1 only says what is there, 0 nothing at all; "SWEET BUSCLK").
  What is not taken: the profiler, our HFS changes (0220, 0221).
- **Build**: `.github/workflows/xnu27.yml` (a GitHub Mac; `build.sh`), with blacktop's darwin-xnu-build as `xnu/`. The iOS target of XNU,
  as scion-kernel's `tools/ios27/build-xnu-ios.sh`. No Kernel Debug Kit: the tree's stand-in headers (`EXTERNAL_HEADERS/scion-vmapple`).

Not taken from scion-kernel: anything about Apple's sign-in, store or DRM.

**A start without a system**: `sweetprova=SECONDS` (with `rd=ufsroot0`). The card is only read, the keys, the touch screen and the GPU start as
always, and after that time the reset unit's watchdog (0227) brings the phone back to Android. The whole text of the start is then in Android's
`/sys/fs/pstore/console-ramoops-0` (root). For a kernel that has not been on the phone before.

**Wi-Fi** (off; never on the phone yet): `bsd/dev/lamu_connsys.c`, `lamu_wifi.c`, `lamu_wpa.c` come from github.com/oosexgang/xnu-kernel-mtk-helio (branch ios27, c408a46,
MIT), written for another phone with this very chip and radio (MT6768, MT6631); `lamu_connsys_glue.c` is between them and this tree, whose own station layer and Apple80211
side (Scion's `hakios.sta.c`, `hakios.net.c`, `hakios.apple80211.c`) they talk to. Boot-args `connsys_step=N` (17: networks joined), `connsys_emi=ADDR,SIZE` and
`connsys_dma=ADDR,SIZE` (the memory that Android's kernel sets aside for the radio, hex: on this phone `0xbf000000,0x400000` and `0xbe000000,0x410000`), `connsys_delay=S` (40: seconds from the root to the radio; `en0`
itself is made before the root, because iOS's Wi-Fi program looks for it once, as soon as it runs). The firmware is the phone's own, from Android's /vendor/firmware into
`/private/var/sweet/wifi` (tools/ios27/ios27.sh does it before a start with such a payload). Android's Wi-Fi and Bluetooth have to be off at the jump: the driver powers CONNSYS up from nothing.

**Battery** (never on the phone yet): `mtkbatt=1` starts `bsd/dev/lamu_battery.c`, from the same source (`mtk_battery.c`, MIT + the kernel's own licence): the MT6358's fuel gauge and
charger state, read every few seconds over the PMIC's bus. `SweetBattery.cpp` publishes it in place of the fixed 100 % that it says without; the cell is this phone's (5200 mAh).

**The screen's light** (since 26/12; never on the phone yet): `backlight=1` publishes the `AppleARMBacklight` that iOS 27's CoreBrightness looks for (Scion's `SweetBacklight.cpp`; without it iOS never
turns the display off), and `bsd/dev/lamu_panel.c` gives its nits to the panel (0 to 500 on 0 to 2047) and puts the light out at iOS's own display off. The commands are the panel's own driver's, read in
LineageOS/android_kernel_motorola_lamu-modules (`txd_setbacklight_cmdq`, `mtk_dsi_vm_cmdq`): DCS 0x51 in the front porch. The pictures go on in the dark; a Power press that iOS does not answer within
3 s lights the screen all the same. `sweetpanel=0`: nothing is sent, 2: every level is said ("SWEET PANEL: ...").

**The A75s in the dark** (since 26/12; never on the phone yet): 20 s after iOS turned the display off, `big_cores_dark()` (`bsd/dev/sweet_keys.c`) puts them where Android parks them,
849 MHz at 0.675 V instead of 2.0 GHz at 1.1 V; the Power key or a display on brings them back by the steps of every start (~5 ms). `sweetdark=SECONDS`, 0 off. Without `backlight=1` iOS
never turns the display off, so it never runs.

**Turns for groups that never sleep** (0230, since 26/12, `osfmk/kern/sched_clutch.c`): XNU orders a bucket's thread groups by a score made of the time a group used and the time it was
blocked, and ages the used time of a group that waits, so that it does not starve. With no blocked time at all that gives 0 and 0, which means "as before": the score stays 0. On a machine
with more to run than processors, the window server's and SpringBoard's default threads waited for minutes. Now a group that waited counts as blocked for 1 ms at least, the interval is
divided by the number of processors, and each waiting thread counts, up to 8. `sweetturns=0`: the original way; 2: the 1 ms is for each waiting thread, up to 16 (no clear difference in QEMU).

**`disable-attention-checks=1`** is Apple's own (AttentionAwareness, `_deviceSupportsPearl`): without it iOS asks the Face ID camera, which is not there, whether somebody looks at the
screen, before it dims and locks by itself.
