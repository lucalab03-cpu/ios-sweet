# iOS 16 on sweet (Redmi Note 10 Pro, SM7150) - working notes

## The goal (user, 2026-11-23): a phone for every day, on iOS 27

The user's words, to keep in front of every decision: the lamu is to become a phone used every day, and the work
does not stop until it is one. That means, in the end: a fast GPU for the whole system, the screen recognised (status
bar, lock screen clock), wallpaper, Wi-Fi, Bluetooth, audio (speaker, earpiece, microphone), cellular calls, SMS and
data, camera, battery and charging, sleep, sensors, and stability over days. Plan agreed on 2026-11-23: finish on
iOS 16 the pieces that carry over (GPU speed, display, hardware drivers), try iOS 27 in parallel as a low-cost
experiment, then move to iOS 27 with the drivers. Every round should bring the phone closer to daily use;
measure against that list.

The user (2026-11-24, 18:50): **it is for daily use, so it must be optimised to the top** -- smooth as a real
iPhone (a Pixel Fold port showed iPhone-like fluidity). The Mali-G52 MC2 is a low-end GPU and the path adds costs
(Metal -> metal2vulkan -> PanVK, a CPU copy and scale to the panel), so performance work is never "done" while
anything stutters: remove every wait in the path, show GPU frames without the CPU copy (the display's own
overlay/scaler), fewer job chains per frame, then power (GPU DVFS, idle) without losing smoothness.

The user again (2026-11-24): **everything has to work as on a real iPhone** - no subset of apps or features counts as
done. Order of work stays: the graphics base first (GPU speed, app switcher, wallpaper, status bar), then the hardware
(Wi-Fi, audio, Bluetooth, cellular, camera, sensors, battery), then the move to iOS 27.

**Final form (user, 2026-11-25 00:10):** a **flashable zip, installed like an Android ROM**, and it must be perfect:
the user must be able to **set it up and use it like a real iPhone** (first-run setup included: today's image
skips Setup through purplebuddy/activation tweaks, image v14). Everything done by hand now (go-ios.sh from Android,
GPU OPP/cpufreq pinning, dropbox drops, root.cmd fixes, boot-args) has to end up inside that package.

### The checklist (the iOSOnAnd tracker's areas, user 2026-11-24) and where the lamu stands

The user's list of what has to work. State from our own logs and the user's eyes, 2026-11-24 18:10
(payload-i, iOS 16.7.16):

| Area | State | What we have / what is missing |
| --- | --- | --- |
| Boot to Home Screen | works | go-ios.sh from Android; home, lock screen (clock, date, "100% Charged"), App Library |
| SpringBoard stability | in progress | runs; crashed at launch in CoreTelephony without CommCenter; Messages/Photos launch to black; "Waiting..." under icons |
| GPU compositing | in progress | Mali-G52 at 823 MHz, metal2 + PanVK, job queue; **10-20 fps** (heavy frames 70-100 ms, GPU ~1/3 busy; profiler 0144), CPU copy 12 ms/frame, black flashes reduced (0140/0141), wallpaper black |
| Metal acceleration | in progress | backboardd, PosterBoard and apps (metal.allow) get the device; mtltest passes |
| OpenGL ES acceleration | unknown | Gallium/panfrost GLES built (gltest, shadertest pass) but not wired for apps |
| Auto-brightness | not started | light sensor LTR569 (corrected 26/12: it exists, behind the sensor hub); backlight fixed |
| Touch + buttons | works | ILITEK touch, power and volume keys |
| Keyboard input | unknown | not tried |
| Haptics | not started | vibrator (Android: leds-vibrator) |
| Sensors (general) | not started | sensor hub (accelhub, gyrohub, alspshub in the Android dump) |
| Audio output | not started | VirtualAudio disabled; mediaserverd crashes in VideoToolbox |
| Camera capture | not started | |
| Video encode (HEVC) | not started | |
| Wi-Fi | not started | MT6768 CONNSYS (wlan_drv_gen4m_6768, wmt_drv); references: a22-5g fork's redwood_a22wifi.c, wifi-x6826b.md |
| Bluetooth | not started | CONNSYS bt_drv_connac1x |
| Cellular modem / Phone calls / SMS | not started | CCCI modem (MOLY.LR12A.R3.MP.V340.4.P43); CommCenter removed from the image |
| Battery reporting | partial | "100% Charged" shown: a fixed answer, not the MT6358 fuel gauge |
| Thermals under load | not started | GPU fixed at 823 MHz, no throttling |
| Passcode | unknown | |
| Face ID | not applicable | no hardware (fingerprint reader instead: fpc/goodix) |
| Wallet | unknown | |
| (ours) Date and time | works | 0143: MT6358 RTC read at boot (UTC), observed 2026-11-24 18:56 boot |
| (ours) Wallpaper | broken | PosterBoard: RunningBoard refuses posterkit.host -> assert; mediaserverd needed |
| (ours) Settings > About | broken | hangs (main thread in a dispatch wait) |

### Reaching iOS 27

The present work (iOS 16.7.16, xnu-8796, iPhone X files) is the base. Prior art for the jump: HakiOS
(github.com/oosexgang/hakios-xnu-kernel, read 2026-11-23) runs xnu-12377.121.6 (Darwin 26/27) and shows the home
screen of Darwin 26.6.2 / 27.2 (iPhone12,1 files) on a Snapdragon 780G **without PAC**, drawn in software: its
`arch/arm64/tools/pacstrip.c` rewrites the arm64e shared cache's PAC instructions and re-signs the pages
(Documentation/darwin26-boot.md). The MT6768's Cortex-A75/A55 have no PAC either, so that is the way for us too.
Their components/ (wallpaper: PosterBoard poster choice; statusbar: visual providers by screen width) and
Documentation/metal-glass.md (Liquid Glass needs the GPU) are the references. Keep new drivers portable between
xnu-8796 and xnu-12377.

## Agent handoff / active work (2026-11-16, latest)

**Read `docs/METAL-PANVK.md` first: it is the up-to-date log.** Everything from "UPDATE 2026-10-18" down
describes the first device (`sweet`, Redmi Note 10 Pro, SM7150, CPU rendering) and stops there.

**The live target is the Moto G05 (MT6768 "lamu", Mali-G52 MC2).** Kernel patches 0100-0119 (eMMC root,
framebuffer, touch, keys, CONN, DMA) and 0121-0134 (SweetMali GPU service, Metal plugin, write-combined
buffers, host-page import, no per-job cache cleaning). The iOS userland gets Metal through the NativeMetal
frontend + metal2vulkan + PanVK (`tools/metal2`, `tools/panvk-ios`, `tools/mesa-ios`); the Gallium path
(`gltest`, `drawtest`, `shadertest`) is the older fallback.

**State 2026-11-16:** the home screen renders through Metal (icons, dock, search pill, widgets, touch).
Open, in order:

1. **The wallpaper is black.** PosterBoard dies 30-70 s after every launch with SIGTRAP in
   `-[PBFPosterExtensionDataStore _stateLock_setupSwitcherConfigurationForFirstTime]`, reached from the
   prewarm path (`PRSServer` -> `PBFPosterExtensionDataStoreXPCServiceGlue` -> `prewarmWithCompletion:` ->
   `executeUpdate:` -> `_stateLock_updateExtensions:`): a switcher configuration is already in memory while
   the store believes it is the first run. `tools/sweetfs` (outbox3, 2026-11-15) finds no such state on
   disk: `.../Application Support/PRBPosterExtensionDataStore/59/{Extensions,GalleryCache}` exist and are
   empty, while `com.apple.PosterBoard.plist` already holds PosterBoard's own keys (locale en_US,
   SnapshotsBuildVersion 20H392). The configuration is therefore built in memory and never persisted, so
   every later update re-enters the first-time path. **sweetfs v3 (2026-11-16) waits 45 s, re-lists the
   store and probes the write pattern (create/write/fsync/close/rename/unlink/mkdir) inside it, printing
   every errno; not built or run yet.** After that: disassemble that method in `PosterBoard.framework` for
   the exact precondition, or make the store's state coherently absent before the first prewarm.
2. **Speed.** Frames go through synchronous submits: 105-124 ms from commit to completion, 159 commits in
   about 6 minutes. Patch 0134 removed the per-job cache cleaning (a buffer is cleaned when it is made);
   every 256 jobs the kernel logs GPU time, the longest job and the cleaning time. The Mali runs at 364 MHz
   (`mfg_sel = syspll_d3`); raising it needs the PMIC's VGPU buck as well.
3. **Real syncobjs and async submit** (Vulkan phase 4), then the rest of the GPU clients (SpringBoard,
   apps, WebKit) instead of only the `/var/sweet/metal.allow` list.

### 2026-11-25 00:30: payload-o (observed) and 0149 (CI 45508745873)

- User: **much more fluid and responsive**, touch works, About still not entered (opened before/at the release?).
- `DMA writes verified on all checked writes, no more checks` (1024 writes read back with PIO): DMA writes work.
- `panel memory mapped cached`: copy **12.2 ms** (11.5 before): no gain, a little loss (the clean). The stores are
  not the bottleneck either -> the 4-byte loads from the source surface are. 0149: memcpy each source row once into a
  cached 2-row buffer, stats print "source rows read N us". Next payload: `sweetfb_fbcache=0` (back to WC panel).
- About: the release comes at 90 s; Settings opened earlier stays waiting. Next payload `sweetquiet=20`.
- fetch756 = stale (drop applied this boot): sweetfind's result next boot.

### 2026-11-25 00:15: round o (built, not run): verified DMA writes, cached panel, sweetfind

- **0148** sweet_ufs.c: with `ufsdmaw=1` writes go through DMA; the first `ufsdmawverify` (default 1024) are read back
  with PIO and compared; mismatch, failed read-back or DMA error -> the range is rewritten with PIO and DMA writes stay
  off (reads keep DMA). SweetFramebuffer.cpp: the panel memory is written through a kIOMapCopybackCache mapping and
  the written rows are cleaned (IOFlushProcessorCache) after each blit/copy/fade step (`sweetfb_fbcache=0` = old WC).
  Why: the copy took 11.5 ms on an A75 at 2.0 GHz as on an A55 at 1.7 GHz -> stores to WC memory set the pace.
- `tools/sweetfind` (pbwrap): names containing a string under DIRs, 8 levels, directory entries only.
- Scanout note: the display engines on MT6768 go through the M4U; our surfaces live above 4 GiB (XNU's memory), the
  OVL reads the bootloader fb at 0x78200000. Real scanout needs M4U mappings plus disp_rsz0 (MTK resizers scale up and
  down) plus mutex/mmsys routing: several rounds.
- CI xnu 45505379353, pbwrap 45505383276; **bundle 45507559261 = `sweet-bundle-o`** (6.6 MB).
- Plan: payload-o = payload-n-dma + kernel o + `ufsdmaw=1` (io=0x16 removed: it showed nothing); drop-o = root.cmd
  (sweetfind Poster / ExtensionKit) + sweetfind.
- **Built 00:15:** `out/payload-o.bin` (ufsdma=1 ufsdmaw=1 io=0), `out/drop-o.zip` (root.cmd + sweetfind).

### 2026-11-24 23:50: payload-n-dma (observed): DMA works, About opens -- new base

- **eMMC DMA works with 0147:** `DMA self-test OK: 128 KiB in 14486 us (PIO) vs 1001 us (DMA)`, `DMA verified on all
  checked reads, no more checks` (512 reads compared with PIO); no failure, touch fine (1 timeout, 31 gestures).
  User: boot to home in about a minute, "much faster". Profiler: emmc_read_sectors gone from the top (was 77% of a
  CPU); ufs_write_blocks (PIO writes) 8%; ml_set_interrupts_enabled 50% (idle counted as busy, see 22:10).
- **About:** `SWEET: D22AP busy 1 after 90 s: released, so that IOKit goes quiet` at 90 s; Settings opened before it
  stayed waiting; after closing it (switcher froze with the "white line" for ~2 min, then recovered) **About opens**.
  Shows Model = a barcode-like garbage string (no model number from MobileGestalt), Serial N/A, Capacity 17 GB,
  **Available 2.58 GB** (watch the debug logs/caches). io=0x16 printed no IOKit probe/start lines into the log ring
  (IOKit's debug output does not reach it), so the busy holder is still unnamed.
- **Base now: payload-n-dma** (kernel 45499183935: 0144-0147; ufsdma=1, io=0x16 can go).

### 2026-11-24 23:40: About's cause found (sweetbusy), DMA order fixed (0147, built)

- sweetbusy (fetch1457, payload-m and m2 boots): `IOKitWaitQuiet(1 s) -> 0xe00002d6 (NOT quiet)`,
  **`BUSY IOPlatformExpertDevice "D22AP" busy 1  IOService:/`**, 187-197 services, no other busy one, at 2, 8 and 9
  minutes after boot. configd's InterfaceNamer waits for quiet -> About hangs.
- mtk-sd.c (android common kernel, read 23:15): the command is written first; msdc_start_data (descriptors, DMA_SA,
  DMA_CTRL_START) runs only from msdc_cmd_next after the response. Ours started DMA first and msdc_cmd() then
  cleared FIFO and interrupts under the running engine.
- **0147**: sweet_ufs.c issues the command (PIO bit cleared) and programs/starts the DMA only after CMDRDY;
  SweetPlatformExpert starts a thread that after `sweetquiet` s (default 90, 0 = off) logs and releases
  IOPlatformExpertDevice's busy count (`SWEET: <name> busy N after 90 s: released...`). adjustBusy below 0 only
  reports "bad busy count" (no panic).
- CI xnu 45499183935 (Intel) OK; bundle 45500888795 = `sweet-kernel-n` (kernel only, 6.5 MB zip).
- Plan: payload-n = payload-m2 + kernel n + `io=0x16` (probe/start/match logging, to name the stuck matching);
  payload-n-dma = the same with `ufsdma=1` (touch may die if DMA still fails: reboot with n).
- Display scanout: Android dump (platform-devices.txt) lists disp_rsz0 @0x14015000, disp_ovl0 @0x1400b000,
  ovl0_2l @0x1400c000, rdma0 @0x1400d000, disp_mutex0 @0x14001000, mmsys_config @0x14000000 (mediatek-drm binds
  disp_rsz0, comp_id 66). Next: a read-only register dump of that path, then OVL->RSZ scanout of the surface.

### 2026-11-24 23:10: DMA breaks the touch (observed); CPU clocks were already at max

- payload-m second boot (log-area 152a55ad, fetch157 fresh): DMA again fails at the first real read (16 sectors),
  recovery OK, **touch dead again** (SPI timeouts from the first poll). Best window 393 swaps / 10 s (~39 fps);
  mesa_shader_cache dir 2176 -> 5576 bytes. `/Applications/PaperBoard.app/PlugIns` holds only LegacyPoster.appex,
  PosterBoard.app none: the poster extensions are missing from the image. sweetbusy ran (`exec sweetbusy`) but no
  /var/tmp/sweetbusy.txt reached the outbox (the forked child probably did not survive): make it write at start.
- **payload-m2 (ufsdma=0, 0146 kept): touch works (user 23:10).** So the failed DMA transfer is what kills the
  touch's SPI (stray DMA write somewhere): **never boot with ufsdma=1 again until the DMA is understood** (it may
  corrupt memory, and through it the filesystem).
- go-ios.sh already sets cpufreq governor performance: policy0 (A55) 1.7 GHz, policy6 (A75) 2.0 GHz. The presenter on
  CPU 7 (A75) copies in 11.5 ms vs 12.4 on the A55s: the copy is memory-bound. Next big step: display-block scanout of
  the surface (no copy).
- **Current base: payload-m2** (kernel 45492740119 with 0144-0146, boot-args without ufsdma, sweetsample=-).

### 2026-11-24 23:05: payload-m first boot (observed): DMA fails again but recovers; touch dead; payload-m2

Log-area of the 22:51 boot (payload-m, drop-m applied during it; fetch1544 = fetch144, md5 82780282: the outbox is
written only after a drop is applied, which takes minutes on PIO, so fetches in a drop's boot are stale):
- `PATCH_BIT2 0x2489180f -> 0x2489180f`: SUPPORT_64G was already set. Self-test OK again (14502 us PIO vs 1006 us DMA).
- First real read: `DMA read of 40 sectors at 0x1a1ddee0 failed (60, int 0x100, sts 0x3, dma_ctrl 0x6108,
  dma_cfg 0x6, h4 0x1, pb2 0x2489180f)`, then `recovery: CMD12 0, card ready 0`, `DMA disabled after an error, back
  to PIO`: **0145's recovery works, the boot went on.** dma_cfg bit 2 set (meaning unknown; possibly a descriptor
  checksum error flag in the vendor driver: to check). Why 1-BD reads fail after a 4-BD self-test passes: open.
- **Touch dead this boot:** `SWEET TOUCH: SPI transfer timeout` from the first poll on (3 lines = 400+ timeouts),
  0 gestures; earlier boots had 1 timeout then reports. Suspects: the failed DMA writing to a wrong address
  (stray DMA), or 0146 (presenter bound to CPU 7). **Stop ufsdma until understood.**
- Presenter on CPU 7: copy 11.5 ms (12.4 before): the A75 is barely faster -> the big cluster probably runs at a
  low clock (CPU DVFS is whatever Android left; nobody drives it under XNU). Best window **324 swaps in 10 s (32 fps)**.
- **payload-m2** = payload-m with `ufsdma=0` (0146 kept): tells DMA vs 0146 for the touch. Proposed with it: CPU
  governor to performance on Android before go-ios.sh (as the GPU OPP), to test the clock theory.

### 2026-11-24 22:45: payload-k second boot (observed) and round m (CI running)

Log-area + fetch144 of the 22:22 boot (payload-k; fetch is fresh again, md5 82780282...):
- HFS journal replayed after the l/l2 failures (`jnl: ... journal replay done`, `hfs: mounted iOSRoot`).
- **Shader cache works:** `/var/sweet/m2v-cache/backboardd.orig/mesa/mesa_shader_cache` full of entries; PanVK share of
  backboardd's user samples 73% -> 12.5% (bi_allocate_registers 184 samples left), the rest QuartzCore & co. (82.6%).
- **eMMC PIO still 77% of one CPU averaged over the boot** (emmc_read_sectors 57128 samples / 74108 rounds).
- `pipelines.log` 7.2 MB in one boot (METAL2VULKAN_LOG_PIPELINES): now opt-in (`/var/sweet/m2v-pipelog`), round m deletes it.
- **Entitlements (sweetents):** PosterBoard.orig/.inj carry com.apple.runningboard.posterkit.host; the pbwrap wrapper
  and the `PosterBoard` it replaced carry none. With the original binary back (this boot) PosterBoard still dies:
  `Invalid condition not satisfying: !_stateLock_switcherConfiguration`, sig 5, from a prewarm session over XPC.
  So the entitlement was not the only cause; the data-store first-run state remains (see 2026-11-16 item 1).
- **About (sweetsym of the b13 sample):** main thread `_SCNetworkInterfaceCopyAllWithPreferences` (SystemConfiguration)
  <- GeneralSettingsUI, blocked on a dispatch_sync; another thread inside `_SCNetworkInterfaceCopyAllWithPreferences`
  sits in `SCDynamicStoreNotifyWait`: waiting for configd (InterfaceNamer), which waits for IOKit to go quiet.
  Guess: one of our IOKit services never leaves its busy state. `tools/sweetbusy` lists busy services.

Round m (pushed c8300d4; CI xnu 45491811308, metal2 45491815780, pbwrap 45491821501, all Intel):
- **0145** (sweet_ufs.c): set MSDC_PATCH_BIT2 bit 1 (SUPPORT_64G, as mtk-sd.c msdc_init_hw for 36-bit DMA) before the
  self-test, logging old/new; after a DMA error: reset, back to PIO, **CMD12 (R1b) + CMD13 until "tran"**
  (`SWEET EMMC: recovery: ...`), register dump in the failure line; DMA off at the first error.
- `tools/sweetbusy`: forks, after 120 s and 180 s appends busy services, network-looking ones, root busy state and
  IOKitWaitQuiet(1 s) to /var/tmp/sweetbusy.txt.
- metal2: pipeline log opt-in. Bundle takes a pbwrap run (its usr/local/bin tools).
- `out/drop-m` root.cmd (repo tools/pbwrap/root.cmd): rm pipelines.log, run sweetbusy, crash logs, cache listing.
- **0146** (SweetFramebuffer.cpp): the presenter thread binds itself to CPU 7, a Cortex-A75 (`sweetfb_cpu`, -1 =
  anywhere). Why: the 12.4 ms copy is CPU-bound, not memory-bound: IOSurfaces are IOBufferMemoryDescriptors whose kernel
  mapping (getBytesNoCopy) is cached (IMPORT_HOST keeps pages cached, metal2vulkan flushes them, `sys_dcache_flush`);
  the loop does a gather, up to three averages and a store per panel pixel (~18 cycles x 1.15 M px on an A55).
- root.cmd also lists /Applications/PaperBoard.app/PlugIns (PosterBoard.app has no PlugIns: are there poster
  extensions at all? sweetposter.log shows PosterBoard never reached a store write before the assert, so the
  first-time setup runs twice in one process rather than failing to persist).
- CI: xnu 45492740119 (0145+0146), metal2 45491815780, pbwrap 45491821501 (sweetbusy); **bundle 45494719740 =
  `sweet-bundle-m`** (33.8 MB): kernel, PanVK (same as k), driver (pipeline log opt-in), pbwrap tools.
- **Built 22:52 (not run):** `out/payload-m.bin` (sha256 108e086a...) = payload-k + kernel 45492740119 + `ufsdma=1
  sweetsample=-`; `out/drop-m.zip` = root.cmd round m, sweetbusy, SweetMTLDriver (metal2 45491815780).

### 2026-11-24 22:10: payload-k first boot -- the profiler's first answers (observed), payload-l (ufsdma=1, NOT run)

Log-area of the 21:51 boot (payload-k, drop-k applied during it; first boot of the new PanVK/driver, caches empty).
The uploaded fetch (d6ff3aed) is **byte-identical** to the fetches of 17:37, 18:10 and 19:02 (md5 ed0a9fb9...): the
outbox has not been refreshed since the 17:37 boot, or the old file was sent. fetch16's "stale" contents (sweetroot.log,
sweetsym.txt, sweetboot.log) come from that. Ask for a fresh fetch under a new name and what the command prints.
- **Kernel time (PRF K, symbolized with nm of the bundle's kernel): `emmc_read_sectors` = 55-99% of one CPU in
  almost every 10 s window for ~4 minutes after boot**, `ufs_write_blocks` up to 42%. The eMMC runs **PIO** (the CPU
  moves every word through the FIFO, one command at a time): `ufsdma` was never set. Every page-in waits on it.
  SpringBoard's main thread (tid 253) was 30-39% of a CPU, all in the kernel.
- `ml_set_interrupts_enabled_with_debug` 20-70%: most likely idle time counted as busy (XNU idles on the blocking
  thread's context in processor_idle, so the IPI lands where interrupts are re-enabled). Read busy % with that in mind.
- **backboardd user samples: 73% in libvulkan_panfrost.dylib, 65% of all in `bi_register_allocate`** (Bifrost
  register allocation), then bi_pack, nir passes: the window server compiles shaders. With the shader cache this
  should go from the next boot (to verify: mesa/ under /var/sweet/m2v-cache/backboardd.orig).
- metal2vulkan's own code: under 1% (NBLibrary functionNames, Problem Debug fmt, live_bind).
- Threads named: metal2vulkan-scheduler, -queue-wait-0, -shader-cache, -completion, -handlers.
- CPUs 6-7 (A75) the least busy in most windows; CPU 0 the most.
- Video 21:56: Settings opens to a black card (stuck, first boot), App Library opens. Screenshot: "Waiting..." over
  Photos and Settings, wallpaper black, 12:55 = the RTC's UTC time shown in Cupertino's zone (21:55 Rome).
- **Time zone:** the clock is right (RTC UTC), the zone is America/Los_Angeles: SpringBoard's log stamps are 9 h
  behind. User: set Rome in Settings; else set /var/db/timezone/localtime in a round.
- **payload-l** = payload-k + `ufsdma=1`: 0115/0117/0118's MSDC descriptor DMA for reads after a self-test (PIO vs
  DMA on 128 KiB, compared); the first 512 DMA reads are re-read with PIO and compared (mismatch -> DMA off, PIO
  data used); writes stay PIO (ufsdmaw not set). Look for `SWEET EMMC: DMA self-test` / `DMA verified` in the log.
- **payload-l result (22:14, user): froze, then rebooted.** The log-area taken after it is byte-identical to the 21:51
  boot's (wp 221062, same RTC line): **the payload-l boot never flushed its log**, so it died before or soon after the
  eMMC init (DMA self-test, or the first DMA reads; a DMA write into the wrong memory would also explain a panic).
  fetch18 (fresh command, new name) is again the 17:37 outbox (md5 ed0a9fb9...): the phone's outbox is not refreshed.
- **payload-l2** = payload-l + `sweetfb_noconsole=0` (kernel text on the screen): a photo/video of the last lines
  tells where DMA fails. Recommended order: payload-k first (shader cache, stable), then l2 for one minute.
- **payload-l2 photos (22:18, user, 14 screen photos; log-area not written: md5 8d752fef = the 21:51 boot's):**
  `SWEET EMMC: bounce buffer at 0x14485c000 is above 4 GiB, DMA_SA_H4BIT test reads 0xf`;
  **`DMA self-test OK: 128 KiB in 14489 us (PIO) vs 993 us (DMA)`** -> PIO is ~9 MB/s, DMA ~130 MB/s (15x).
  Then the first real reads: `DMA read of 32 sectors at 0x1a1ddb50 failed (60, int 0x100)` (timeout, only CMDRDY),
  `DMA read of 8 sectors ... failed (5, int 0)`, `DMA disabled after repeated errors, back to PIO`, but **PIO then
  fails too** (`read of 8 sectors ... failed (5)`, `controller still busy after DMA`): the controller stays stuck,
  HFS journal replay fails, `write of 8 sectors ... failed (5)` (nothing written), `cannot mount root, errno = 19`.
  The disk was not changed by l/l2 (writes failed; DMA data was never used unverified). Next: after a DMA failure
  reset/re-init the MSDC so PIO works again; find why a 1-BD 16 KiB read times out after the 4-BD self-test passed
  (buffer above 4 GiB: check the high address bits in GPD/BD as mtk-sd.c sets them).

### 2026-11-24 19:40: payload-j booted (observed), where the time goes, and round k (CI running)

**Observed (fetch16 + log-area of the 18:56 boot, payload-j = 0142 + 0143):**
- **RTC works:** `SWEET RTC: 2026-11-24 17:56:37 UTC from the MT6358, calendar set`.
- Presenter at best **197 swaps in 10 s (20 fps)**, copy 12.4 ms per frame (12.3-13.2), GPU wait 1.4-22 ms.
- Mali: 256 chains in 0.45-1 s, **GPU busy 113-412 ms of them (about a third)**, slot overlap 0, longest
  chain 16-53 ms, 823 MHz, no faults. **The GPU is not the limit.**
- backboardd telemetry (161 commits with per-buffer timing): draws 0-10 -> commit-to-callback 4.5 ms; 10-40 ->
  30 ms; **40-80 draws (rp ~10, the blurs) -> 72 ms; 80+ -> 97 ms**. GPU share of a heavy frame is ~15-20 ms,
  the rest is CPU (metal2vulkan + PanVK recording/submitting) or waiting.
- **Pipelines: `T pipeline n=120 total=16944ms max=2946ms`** in one boot, with `V cache hit129 miss4`:
  metal2vulkan's cache hits do not save the expensive part. **PanVK is built `-Dshader-cache=disabled`.**
  `V vkpipe n=0`: the VkPipelines (made at draws) are not measured (METAL2VULKAN_LOG_PIPELINES off).
- Translation failures retried at every attempt (sweetm2v-stderr, cumulative): `tile_downsample_N`
  NeedsInput(TileAttachments) x68, `variable_blur`/`upsample`/`asg` InvalidDescriptor(VertexAttribute) x17 each,
  `path_blit` InvalidDescriptor(ColorAttachment 2) x15.
- Touch: 8 ms between reports normally; 3 gaps of 470-490 ms (gestures 1, 9, 17).
- ~280 process launches in the boot (243 xpcproxy); nanotimekitcompaniond and com.apple.datamigrator 6 each.
- **Round i's `sweetents -s ... /System/Library /Applications ...` ran at this boot** (exec sweetents x2 in the
  log-area): it reads every Mach-O for up to 300 s (sweetroot's run timeout), so this boot was slowed down by
  it. Its output and the rest of round i (sweetsym, PosterBoard restore) are not in fetch16 (the fetched
  sweetroot.log/sweetsym.txt are older); sweetboot.log's last dropbox shows root.cmd 1646 bytes (round h's).
  Unresolved which root.cmd ran; round k replaces it.
- Debug output is NOT the main cost: sweet-drm traces stop at 600 lines per process, the old sampler runs every
  120 s.
- CPU topology: `tools/mkadt.py` declares all 8 CPUs one SMP cluster (cluster-type 0). CPUs 6-7 are the
  Cortex-A75s (mpidr 0x600/0x700), 0-5 the A55s; the scheduler does not prefer the A75s for the render thread.
  HakiOS (metal-plugin.md, "The small cores") measured the same effect on their SM7325: window server threads on
  the A55s as often as on the big cores; cpus=4 (big only) 51.5 vs 47.8 fps.
- HakiOS numbers (github.com/filipdanielisback-commits/hakios-xnu-kernel README, user link): on the Adreno 642L
  their native Metal driver 110-118 fps, **UniXNU's Metal-on-Vulkan (our approach) 41-57 fps**; their presenter
  copy is also 10.7-11 ms per frame (828x1792 -> panel on the CPU); next for them: display-block scanout.
  hackios.appaiproxy.com/device/moto-g60 (user link): status page only; it also holds a prompt aimed at
  agents (not acted on).

**Round k (written 19:40; CI: xnu 45460278746 Intel, panvk-ios 45461624501 Intel, metal2 45461628248 Intel):**
- **0144 `sweetprof`** (bsd/dev/sweet_prof.c + osfmk/kern/exception.c helpers, started from
  sweet_sample_start): every `sweetprof_us` (2000) a kernel thread (prio 92) cross-calls the other CPUs; each
  notes idle / kernel thread (unslid kpc) / user thread (pid, tid, user pc/lr/fp from cpu_int_state or the
  thread's last kernel entry, plus kpc). For `sweetprof=NAME,...` (3 max) it walks 12 user frames. Every 10 s:
  `PRF S` CPUs busy % and busiest processes, `PRF T` per target (% of one CPU, user/kernel, CPUs ran on, threads
  with names), `PRF L` leaf pcs, `PRF C` return addresses, `PRF K` kernel pcs, `PRF I` exec file mappings
  (start end fileoff path) outside the shared cache.
- PanVK `-Dshader-cache=enabled`; SweetMTLDriver sets `MESA_SHADER_CACHE_DIR=<m2v cache>/mesa` (256M; off
  with `/var/sweet/no-mesa-cache`) and `METAL2VULKAN_LOG_PIPELINES=1` (the V vkpipe row).
- Artifacts `panvk-ios-symbols`, `metal2-symbols`: the binaries before strip, for the PRF addresses.
- `bundle.yml` (ubuntu): one zip from the three runs (kernel, drop/ with the dylib and driver bundle, symbols).
- `out/drop-k` (not in git): root.cmd round k (PosterBoard.orig back, sweetents on 4 files only, sweetsym for
  the b13 About sample, cache listings), sym.in, sweetents/sweetsym/sweetroot, sweet-boot.list.
- **CI green:** xnu 45460278746 (0144 compiled, warnings only), panvk-ios 45461624501 (shader-cache enabled, every
  load-time lookup an entrypoint), metal2 45461628248; **bundle 45464521058 = `sweet-bundle-k` (34 MB)** for the user.
- **Built 21:45 (not run):** `out/payload-k.bin` (sha256 fbb07e66...9857) = payload-j's ADT + kernel of 45460278746 +
  `sweetsample=Preferences sweetnull=- sweetprof=backboardd.orig,SpringBoard`; `out/drop-k.zip` = drop-k + the bundle's
  libvulkan_panfrost.dylib and SweetMTLDriver.bundle. Boot twice (the drop installs during the first); the shader
  cache fills on the first boot with the new driver and pays off on the one after. Symbols in `art/bk/symbols`.
- Payload-k plan: payload-j's boot-args with `sweetsample=Preferences` (About's blocked main thread),
  `sweetnull=-`, `sweetprof=backboardd.orig,SpringBoard`. **Not done: Preferences out of metal.allow** (without
  Metal, Settings crashes in CoreImage at launch, tools/metal-allow/README.md).

### 2026-11-24 18:25: patch 0143 (date and time from the MT6358 RTC) and the wallpaper try (written, NOT run)

- **0143**: `sweet_mali_init` (called from sweet_ufs_init, before the keys driver polls the PMIC wrapper) reads the
  MT6358 RTC through WACS2 (base 0x0588: TC_SEC 0x0a, MIN 0x0c, HOU 0x0e, DOM 0x10, MTH 0x14, YEA 0x16; year + 1968;
  UTC, as Android's rtc-mt6397 keeps it) and calls `clock_set_calendar_microtime`. Log `SWEET RTC: YYYY-MM-DD hh:mm:ss
  UTC from the MT6358, calendar set (N)`; `sweetrtc=0` = off. The time zone is iOS's own (Settings > General > Date
  & Time; the crash reports show -0800, Pacific).
- Wallpaper try in drop-i: **PosterBoard back to its own binary** (no pbwrap wrapper): if RunningBoard was checking
  the wrapper, which carries no entitlements, the prewarm assertion passes. sweetents still reads the entitlements.

### 2026-11-24 18:15: payload-i (0141) still laggy; why: chain-end latency (patch 0142, written, NOT built)

- Video IMG 18:08 (user): lock screen complete (Wednesday December 31, 4:29, 100% Charged, camera button) -- **date and
  time wrong (1969-12-31): no RTC read**; App Library works; Safari start page; Phone keypad; Settings > General >
  About does not open; Messages and Photos launch to black with a spinner for many seconds (MobileSlideShow sig 6
  this boot); **"Waiting..." under Photos and Settings icons** (SpringBoard thinks they are installing).
- Presenter stats: **3-10 swaps a second** (104 in 10 s at best); copy 12.3 ms per frame (828x1792 -> 720x1604
  filtered, on its own thread), GPU wait 2-48 ms average. GPU busy 214-288 ms per 256 chains, chains ~424/s while
  animating: **~40 chains per frame**, each waiting for the previous one of the same client.
- Cause (likely): the queue thread slept 200 us between looks with lck_mtx_sleep_deadline, whose timer leeway
  coalesces that into milliseconds; every chain's end was seen ms late, x40 per frame.
- **0142**: after starting chains the thread watches JOB_INT_RAWSTAT without the lock for up to `sweetmalispin` us
  (default 2000, 0 = off; delay(2) steps), then sleeps with `assert_wait_deadline_with_leeway(..., SYS_CRITICAL |
  LEEWAY, deadline, 0)`; the thread runs at priority 93 (BASEPRI_PREEMPT_HIGH).
- drop-i was not on the phone this boot (drop-h's root.cmd ran again): sweetents and the About naming still to come.

### 2026-11-24 17:55: the crash reports themselves (.ips, copied by sweetroot) name exported functions

Read again on the user's prompt: the .ips JSON reports carry `symbol` for exported functions and the last
exception's backtrace. Found (old reports, still the newest of each):
- **mediaserverd** SIGABRT, uncaught ObjC exception (unrecognized selector, `___forwarding___`) in VideoToolbox
  `FigGetAlignmentForIOSurfaceOutputToDisplayService` <- MediaToolbox `FPSupport_CopyDestinationPixelBufferAttributes
  WithIOSurfaceSupport` <- `itemfig_createRenderTriplesForVideo` (player setup): the display service answers with a
  type it does not expect. The wallpaper needs mediaserverd (MT6768 Infinix notes). Next: its heap text (sweetscan
  has mediaserverd since payload-h) for the selector and class.
- **SpringBoard** SIGSEGV at launch in CoreTelephony `ReregisterClientForAllEvents` <- `_CTServerConnectionRegister
  ForEvent` <- SystemStatusServer `-[STTelephonyStateProvider init]` <- `-[SpringBoard _startSystemStatusServerAnd
  Friends]`: no CommCenter (removed from launchd.plist by sweet-root-tweaks).
- **locationd** SIGBUS, KERN_PROTECTION_FAILURE writing at `OBJC_CLASS_$_NSURLSessionConfiguration` from CFNetwork.
- JetsamEvent: largest process sweet-boot (the dropbox install), 246570 free pages: no memory pressure.
- /Library/Wallpaper/{Collections,Stills,DefaultWallpapers~iphone.plist} exist; PosterBoard.app has no PlugIns.

### 2026-11-24 17:50: patch 0141, the presenter thread (written, NOT built)

- payload-h (0140, sweetfb_sync=1): user: **fewer black flashes, but not fluid**: backboardd's SwapEnd now waits for
  the GPU and copies 720x1604 filtered pixels before it can draw the next frame.
- **0141**: `sweetfb_sync=2` (new default): a kernel thread waits for the swapped frame's GPU chains and copies it at
  once; SwapEnd returns immediately; a frame swapped while the previous one still waits replaces it. `sweetfb_sync=1`
  = 0140's behaviour, `0` = the vsync copy. Every 10 s with swaps: `SWEET FB: in N ms: N swaps, N frames shown (N
  replaced by a newer one), copy N us average N longest, GPU wait N us average`.

### 2026-11-24 17:40: why PosterBoard dies (payload-h: sweetscan heap text, observed)

- PosterBoard.inj SIGTRAP; its heap (`STR` lines): **`Invalid condition not satisfying: !_stateLock_switcherConfiguration`**
  after **`'prewarm 's runtime assertion was invalidated w/ Error Domain=RBSServiceErrorDomain Code=1 "originator
  doesn't have entitlement com.apple.runningboard.posterkit.host"`**, `Prewarm session '<UUID>/prewarm' initiated from
  XPC`. RunningBoard refuses the prewarm's assertion for lack of that entitlement; the store's first-run path is then
  entered twice. No `SWEET AMFI` entitlement warnings (signatures parse). Suspects: the program RunningBoard checks is
  the pbwrap **wrapper** (ad-hoc signed by CI without entitlements; launchd starts it, it execs .inj), or PosterBoard
  (or SpringBoard) never had it here. **tools/sweetents** (pbwrap build): XML entitlements of PosterBoard.orig/.inj, the
  wrapper and SpringBoard, and every Mach-O holding `com.apple.runningboard.posterkit.host`. If the wrapper is the
  cause: sign it with PosterBoard's entitlements.
- Settings > About: one sample, main thread waiting in libdispatch (a dispatch wait) -- named next round (sym13.in).

### 2026-11-24 17:20: payload-g fixes the status bar; patch 0140 for the black flashes (written, NOT built)

- **payload-g** (0139 kernel, `sweetfb_w=828 sweetfb_h=1792`, ADT disp0 canvas 828x1792 and
  **`/product/artwork-device-subtype` 1792**): **the red rdar bar is gone, time and battery show** (user). More
  reactive, but full of **black flashes** and jerky movement; wallpaper black; Settings > About still hangs. GPU at
  823 MHz, 0 faults, no long waits. payload-g2 (also artwork-scale-factor 2) not needed. payload-g = the base.
- Black flashes, likely cause: since 0135 SUBMIT returns before the chain runs, and the framebuffer copied the
  latest swapped surface at the next vsync whether or not the GPU had finished drawing it; nor does it tell
  CoreAnimation when a surface is free (SwapWait returns at once), so CA can draw into a surface being copied.
- **0140**: `sweet_mali_submitted()` (newest queued chain per slot); a swap records it; **`sweetfb_sync=1`
  (default): SwapEnd waits for those chains (<= 100 ms) and copies the frame into the panel before returning**;
  the vsync copy (sweetfb_sync=0, or a power-on redraw) is put off while they run. `SWEET FB: N swaps: ... shown at
  the swap, ... after waiting for the GPU (longest N us), N vsync copies put off` every 1000 swaps.

### 2026-11-24 17:10: the MediaTek HakiOS ports (read, not run) -- the Infinix Hot 20 is an MT6768

Found through hackiosx.dev and hackios.appaiproxy.com (user). **oosexgang/hakios-xnu-kernel, branch `mtk` = the
Infinix Hot 20 (X6826B), MT6768**: the "hakios-mt6768" 0122 cites. Its docs travel in the fork
**github.com/nicolascuaces/hakios-xnu-kernel, branch `a22-5g`** (Galaxy A22 5G, MT6833/Mali-G57: GPU via panfrost
43-52 fps, **CONNSYS Wi-Fi working** `tools/redwood_a22wifi.c`/`redwood_a22connsys.c`, audio and MT6360 charger
experimental). Also **github.com/david7xw/hakios-a22** (Galaxy A22 4G, **MT6769V, Mali-G52 MC2, 720x1600 @2**: GPU
partial). In a22-5g's `docs/`:
- **`x6826b-wallpaper.md` -- the iOS wallpaper on the MT6768**, in order: PosterBoard/PaperBoard launch angels
  among the jobs; **"No compatible wallpaper found on disk (wallpaperIdentifier 7400): the wallpaper exists for @3x
  screens only"** at scale 2 -> they make `-[NSUserDefaults wk_ignoreLogicalScreenClassForWallpaperBundle]` answer YES
  (injected into SpringBoard, CollectionsPoster, PosterBoard, PaperBoard); CollectionsPoster needs **mediaserverd**
  (HEIC decode, `VTTileDecompressionSessionCreate`), which needs **nanoregistryd + nanoprefsyncd** (else waits for
  ever in NanoRegistry) and **mediaremoted**; mediaserverd aborted in AppleCVAPhoto asking Metal for a library at a
  nil URL ("url must not be nil") -> their Metal driver answers a nil URL with an error. Then the whole wallpaper.
- `wifi-x6826b.md` (ru): the Wi-Fi plan for CONNSYS on the MT6768 (upper half: `redwood_apple80211.c`,
  `redwood_sta.c`, the network interface and WPA2 `lx_wpa.c`, shared with their Qualcomm branch; lower half: the
  MediaTek radio, to write). `bluetooth-x6826b.md`, `camera-x6826b.md`, `sensors-x6826b.md`, `x6826b-emmc.md`.
- Ours: PosterBoard dies in the switcher-configuration first-run assert (not their path), our screen is @2x (their
  @3x-only wallpaper problem applies), mediaserverd crashed twice on our phone too.

### 2026-11-24 16:40: first iPhone-11-screen boot (payload-f, 0138) and patch 0139 (written, NOT built)

- Observed: `SWEET FB: AppleCLCD 720x1604 ... presented as 828x1792 (scaled, 326 ppi), vsync time, time, count`;
  backboardd draws 828x1792 surfaces; GPU 823 MHz, queued; Settings launched without crashing (apps have Metal).
  User: more fluid, but text looks low quality, some glitches in the top right corner, **status bar still red**,
  wallpaper still black. MobileGestaltHelper asked the display size (sel 8) but the MG disk cache (keyed by build and
  UUID only) keeps the old 720-wide screen: `drop-mg` removes it (root.cmd), the boot after reads the new one.
- drop-mg found **no MobileGestalt cache** at `systemgroup.com.apple.mobilegestaltcache/...` (the directory does not
  exist on this image), so the cache is not what keeps the red bar. The ADT's **`/product/artwork-device-subtype` is
  0x984 = 2436 (iPhone X)**, with `artwork-scale-factor` 3: UIKit picks status bar providers by that subtype, and a
  2436 subtype does not fit a 414x896 pt @2x screen. Next payload: subtype **1792 (0x700, iPhone XR/11)**, and a second
  one also with artwork-scale-factor 2 (the real XR's; risk: the image's assets are thinned for @3x).
- **0139**: the downscale averages the two neighbouring presented pixels where a panel pixel's centre falls between
  them (a quarter to three quarters), per axis, with a packed 4-channel average (`sweetfb_filter`, default 1).

### 2026-11-24 11:10: Messages/Settings crash in CoreImage; patch 0138 (iPhone 11 screen, vsync) (written, NOT built)

- Boot 10:55 (payload-e, drop-sym4), user: **the app switcher now works** (moved through it and closed apps).
- sweetsym: **MobileSMS and Preferences (sig 11) crash at the same place**: a call through NULL in **CoreImage**
  (unslid 0x194b3858c, +0xcc of a redacted function), called from **MobileIcons** on a dispatch queue: icon rendering
  through CoreImage, in processes the metal.allow gate gives no Metal device. vmd's sig 10 is in objc_release under
  an autorelease pool pop. PosterBoard: EXC_BREAKPOINT (assert), as known. Crash counts on the phone: OTAUpdate 160,
  PosterBoard 26, backboardd.orig 25, SiriSearchFeedback 25, ScreenTimeAgent 15, Preferences 11, SpringBoard 4,
  MobileSMS 3, mediaserverd 2, locationd 2.
- Next drop: `tools/metal-allow/apps` (every app but SpringBoard gets the Metal device).
- **0138** (SweetFramebuffer): `sweetfb_w`/`sweetfb_h` present any size, scaled to the panel (nearest neighbour, the
  0103 path); dot pitch 326 for an 828-wide display (`sweetfb_ppi`); vsync notification now **time, time, counter**
  (HakiOS layout; `sweetfb_vsyncold=1` = old). Payload for the user's "make it an iPhone 11": `sweetfb_w=828
  sweetfb_h=1792` + ADT `/arm-io/disp0` canvas 828x1792 (`repayload.py --adt-u32`); `/chosen/display-scale` is already
  2, `/product/artwork-scale-factor` stays 3 (the image's assets are the iPhone X's @3x). Identity stays iPhone X
  (iPhone10,3): the image's shared cache is A11 arm64; an iPhone 11 identity would ask for arm64e.

### 2026-11-24 11:00: what github.com/popovluka/ios-lemonadep (branch lemonadep) has for us (read, not run)

A sibling port: ios-sweet's tree carried to the OnePlus 9 Pro (SM8350), then moved to furangelz's HackiOS
(hackios-xnu-kernel/-userland, iOS 16.5 of the iPhone X): standalone boot, Adreno 660 through Mesa GL for backboardd,
Metal for apps only (`metal=2`), Wi-Fi (ath11k ported, iOS's own Wi-Fi stack joins from Settings, DHCP), Safari,
location; no audio, Bluetooth, cellular, camera. For us:
- **Status bar / layout:** they present an **iPhone XS Max display, 1242x2688 (414x896 pt @3x)**, scaled to the panel
  by the framebuffer (`fbwidth=1242 fbheight=2688`). Ours: `sweetfb_logical=1` presents 1125x2436 (iPhone X) and
  scales; off by default since the CPU-renderer days (backboardd waited on AppleM2ScalerCSCDriver). Candidate for the
  lamu: **828x1792 @2x (iPhone XR/11, 414x896 pt)**: a status-bar width UIKit knows, only 1.3x our pixels (1242x2688
  would be 2.9x), ADT `/chosen/display-scale` 2.
- **Wallpaper works on their HackiOS 16.5 image**; nothing PosterBoard-specific in their repo (so it comes from
  furangelz's userland or the image).
- **CommCenter:** `tools/sweet-root-tweaks.py` (shared with ours) removes the CommCenter jobs from launchd.plist ("no
  baseband: it crash-loops and Setup blocks on its CoreTelephony XPC"). Fits SpringBoard's crash in CoreTelephony
  `_CTServerConnectionRegisterForEvent` from SystemStatusServer.
- **vsync:** they found CoreAnimation deadlines wrong ("now + now") from the vsync notification's layout. HakiOS's
  MiniIOMobileFramebuffer sends six 32-bit halves: **time, time (presented), counter**. Ours (0046 AppleCLCD::vsyncFired)
  sends **counter, time, 0**: CA reads a counter as the vsync time. Candidate fix, cheap.
- Touch-up at 0,0 bug of theirs: not ours (SweetHIDTouch keeps the last position on lift; only the log says 0,0).

### 2026-11-24 10:52: the user's Android dump (NOT in git: it holds serial numbers)

- `sweetdump.tgz` (made 2026-11-15 on Android 15 for the lamu, `motorola/lamul_ge/lamul:15/VVTA35.51-153`, kernel
  6.6.139-android15): dmesg, logcat, getprop, the live FDT (`fdt.dtb`), iomem/interrupts/memblock, platform devices
  and drivers, i2c/spi devices, all 257 kernel modules (.ko: wlan_drv_gen4m_6768, wmt_drv, bt_drv_connac1x,
  gps_drv_stp, fmradio_drv_mt6631, ccci_* modem, sensors hubs, camera, fingerprint, audio...), vendor/etc (init rc,
  audio policy and aurisys XML, wpa_supplicant, modem/VoLTE rc), dumpsys of audio/battery/display/input/power/
  sensors/telephony/wifi, asound cards, thermal, power_supply. Baseband MOLY.LR12A.R3.MP.V340.4.P43. The reference
  for the hardware work (Wi-Fi/BT/GPS through the CONNSYS WMT, modem through CCCI, audio, sensors). Ask the user for
  it again in a new session; it was unpacked in that session's scratch space only.

### 2026-11-24 10:20: the app-switcher "freeze" explained (observed: video IMG_0450, log-area 9, sweetsym)

- Not a freeze: it **recovers by itself** after a while (user's video). The switcher shows the Settings card and a
  black **Messages** card with a spinner dot: **MobileSMS crashes at launch, twice, SIGSEGV with pc 0** (a call
  through a NULL pointer; lr unslid 0x194b3858c, same in both). During the stall, sample 2: SpringBoard's main thread
  inside a synchronous mach_msg with a deep UIKit/SpringBoard stack; sample 3 on: main thread idle in its run loop.
  0137 logged **no GPU wait** of a second: the GPU path is cleared.
- **tools/sweetsym** works (run by sweetroot, `/var/sweet/sym.in` in, `/var/tmp/sweetsym.txt` out); local symbols are
  `<redacted>` in the device's shared cache, so only exported names and the image come back. Found:
  - SpringBoard SIGSEGV (boot 01:10): in **CoreTelephony** `_CTServerConnectionRegisterForEvent`, called from
    SystemStatusServer (status bar data) -> CommCenter (cellular) is missing or not answering.
  - PosterBoard SIGTRAP: PosterBoard's own code, reached through PosterBoardServices <- BoardServices
    `BSXPCServiceConnectionExecuteCallOut` (an XPC call from SpringBoard: the prewarm path, as known).
  - Settings SIGTRAP: in **PodcastsUI** on a dispatch queue (the Podcasts settings bundle), not in About itself.
- Next naming round: drop-sym2 (sym.in with MobileSMS's crash and the samples of this boot).

### 2026-11-24 01:30: boots with 0136 at 823 MHz (observed) and patch 0137 (written, NOT run)

- **0136 boots (payload-c.bin, `echo 0 > /proc/gpufreqv2/fix_target_opp_index` before go-ios.sh):** `GPU clock 823 MHz
  (Android's mfgpll, kept; CLK_CFG_1 was 0x81810201)`; longest chain 12-25 ms (was 55-188 at 364), GPU 30-40 % busy,
  0 faults, 0 resets; `a client is 8 chains ahead` seen. Phone not hot. User: more reactive.
- **Freeze, twice, entering the app switcher** (swipe up; also once after opening Settings > About): backboardd makes
  two 720x1604 surfaces, SpringBoard a 180x401 snapshot in w30r (BGR10_XR), then no more chains while the kernel
  still logs touches and keys. No chain running or failing. metal2 telemetry: backboardd pipelines `failed=0` (the
  `Compile(InvalidDescriptor(...))` lines are m2vtest's own QuartzCore pairs, not backboardd's); commit-to-callback
  still 100-270 ms per command buffer although the GPU now takes a few ms: the completion path is slow.
- PosterBoard now starts injected (`using inj`, `poster: loaded`) and still dies with SIGTRAP; its report is copied by
  sweetroot at the next boot. Settings (Preferences) also died with SIGTRAP once.
- **0137:** logs any GPU wait of a second: `SweetMali: <proc> waits N ms in SYNCOBJ_WAIT/SUBMIT (chains ahead)/WAIT_BO`,
  a syncobj waited on (polls included) for a second without signalling (`waits on syncobj H (never given a chain |
  its chain unfinished)`), and a queued chain that has not started for a second (`SWEET MALI: chain ... waits N ms to
  start: holds, reset wanted, dependencies ...`).
- Next test (user, 2 boots): empty `/var/sweet/mali-sync-off` by dropbox: backboardd back to synchronous submits with
  the same kernel. App switcher OK then -> the queued mode is at fault; still frozen -> elsewhere.

### 2026-11-24 00:45: patch 0136 (GPU clock from Android, chains-ahead limit) + pbwrap's own switch (written, NOT run)

- **Boot 2026-11-24 00:20 (payload-q, second boot of drop-queue), observed:** `a client asks for mode 1: queued` (one
  client, backboardd); 0 faults, 0 resets. Now GPU-bound: 256 chains in 610 ms with GPU 587 ms (96 %); queue wait
  4.7-41 s per 256 chains (18-160 ms per chain): backboardd runs far ahead. User: "a bit more fluid in some
  animations". PosterBoard still `using orig`: **pbwrap honoured `/var/sweet/noinject`**, which an old inject drop put
  there for backboardd-wrap (removing it would turn backboardd's old injection back on).
- **The GPU's OPP table (Android, /proc/gpufreqv2, 2026-11-24, `gpufreq.txt`):** segment 3, 25 working OPPs from
  299 MHz (0.6125 V) to **823 MHz (0.7375 V)**, VSRAM 0.85 V; the signed table goes to 1000 MHz but this chip's working
  table stops at 823. iOS ran at 364 MHz (syspll_d3). Boot log before 0136: `CLK_CFG_1 0x81810201` = mfg_sel 1
  (mfgpll), ungated, as Android leaves it.
- **0136 kernel:** (1) `sweetmaliclk` (default 1): mfg_sel stays on Android's mfgpll if it is there and ungated; after
  the cores power up the clock is counted (GPU_CYCLE_COUNT over 20 ms) and logged `SWEET MALI: GPU clock N MHz
  (Android's mfgpll, kept ...)`; outside 400-850 MHz it goes back to syspll_d3. The 256-chains line ends with `N MHz`.
  Voltage and PLL are Android's: before go-ios.sh, `echo 7 > /proc/gpufreqv2/fix_target_opp_index` (637 MHz) or
  `echo 0` (823 MHz), checked with `cat /proc/gpufreqv2/gpufreq_status`. Not known yet: whether lamu_gpu.ko or the
  jump change the OPP afterwards (the count will say). (2) `sweetmaliahead` (default 8, 0 = off): a queued client's
  SUBMIT waits while its chain from 8 SUBMITs ago is unfinished (log once: `a client is 8 chains ahead ...`).
- **pbwrap:** kill switch is now `/var/sweet/noposter`. Build: pbwrap workflow (manual dispatch).

### Boot 2026-11-24 00:10: kernel 0135 (payload-q.bin) + drop-queue (observed)

- CI: xnu run 45277485613, panvk-ios run 45277485638 (both from upload 4159784), pbwrap run 45271769401 (f524ceb).
  `payload-q.bin` = payload-60b's ADT and boot-args + kernel.development.sweet sha256 81623abd... (tools/repayload.py).
- Observed (log-area_4, fetch13): `job queue on`; home reached; **0 faults, 0 resets** in the queue's lines; no client
  asked for mode 1 -- the processes ran the OLD PanVK, because sweet-boot installs the 18 MB drop only 100-120 s into
  the boot (after backboardd and PosterBoard have loaded the library). So this boot = new kernel, old userland
  (synchronous through the queue): it works. `256 chains in N ms`: after start-up 0.86-2.7 s wall for 256 chains,
  GPU 0.48-0.88 s of it (slot 0 fragment 0.32-0.73 s, slot 1 0.10-0.18 s), longest chain 34-188 ms, both slots at
  once 0 ms. The GPU is busy about half the time: the rest is the programs waiting in SUBMIT.
- sweetroot (fixed): `patch: 0`, `verify: 0`: PosterBoard.inj now carries sweetposter.dylib. pbwrap's launches this
  boot said "using orig" (they came before sweetroot ran). Next boot (same payload-q, no drop) = the new PanVK in
  queued mode and the first injected PosterBoard.

### New on 2026-11-23 (evening): the GPU job queue, kernel patch 0135 (built 2026-11-24, first boot above)

Point 3 of the list above, the user's "punto 2". Until 0134 every SUBMIT ran its job chain to the end inside the call,
one at a time for the whole GPU, so the program could not record the next frame while the GPU drew this one.

- **Kernel (`bsd/dev/sweet_mali.c`).** A queue per job slot (512 chains each) and a kernel thread that starts a chain
  when its slot is free and every chain it depends on has finished. A chain is known by its fence: slot in bit 62, its
  place in the slot's order below; chains of a slot end in order, so "finished" is a comparison. No GPU interrupt on
  this board: the thread reads JOB_INT_RAWSTAT every 200 us while something runs and sleeps otherwise. On a fault the
  slot gets JS_COMMAND_NEXT NOP (as Open Mapple's MappleGPU) and the GPU is reset once the other slot is idle; an MMU
  fault, or a chain still running after 2 s, resets at once and ends whatever runs. Address-space changes
  (`sweet_mali_mapped`, after every map and unmap) hold the queue: no new chain starts, the running ones finish, then
  AS0 is updated. Every 256 chains: `SWEET MALI: 256 chains in N ms: GPU N ms (slot 0 N, slot 1 N), both slots at
  once N ms, longest N ms, waiting in the queue N ms, N faults, N resets`. Boot-arg `sweetmaliasync=0` = the old
  synchronous path (log: `job queue off`); default on (`job queue on: ...`).
- **Service (`SweetMali.cpp`).** Request 0x4f (`kSweetMode`, {u32 mode = 1, u32 result}) before the first SUBMIT puts
  a client in queued mode: SUBMIT returns at once, out_sync is signalled when the chain ends, and the syncobjs are
  real (4096 per client: CREATE incl. CREATE_SIGNALED, DESTROY, RESET, SIGNAL, WAIT 0xc3, TRANSFER 0xcc). WAIT takes
  **a time from now** (Linux: absolute CLOCK_MONOTONIC), at most 10 s a call; WAIT_FOR_SUBMIT/AVAILABLE wait for a
  SUBMIT to give the syncobj a chain; without them a syncobj with no chain is EINVAL, as on Linux. WAIT_BO also waits
  (time from now). Waits sleep with the service lock let go. Each chain waits for the client's previous chains: Linux's
  panfrost orders jobs that share a buffer and PanVK names its tiler heap in every job, so one program's chains never
  overlapped there either; what overlaps now is the program and the GPU, and different programs. A buffer is freed
  only after the chains that named it (all of the client's, if it ever sent a SUBMIT naming none). Imported pages:
  cleaned before every SUBMIT as before, invalidated after a successful wait when chains finished since the last
  time. A client that does not ask (the PanVK on the phone today) still waits in SUBMIT for its chain, so the new
  kernel works with the old userland.
- **Userland (`tools/panvk-ios/sweet-drm/sweet.drm.c`).** Asks for queued mode right after opening the service; if
  granted, every syncobj call goes to the kernel (absolute times converted, ETIMEDOUT -> ETIME, waits repeated past
  the 10 s cap); sync files carry a kernel syncobj of their own (TRANSFER in, TRANSFER out). Not granted (old kernel,
  `sweetmaliasync=0`), `/var/sweet/mali-sync-off` present, or `SWEET_MALI_SYNC=0`: the in-process syncobjs as before.
  `/var/tmp/sweetdrm.log` says which: `queued SUBMITs, the kernel's syncobjs` or `every chain run to its end ...`.
- **Point 3 off for now:** `tools/metal-allow/apps` (metal.allow + SpringBoard, Preferences, MobileSafari, WebKit) and
  `tools/metal-allow/base` (today's list), one-file drops for later.
- **Payload:** `tools/repayload.py payload-60b.bin KERNEL payload-q.bin --expect "SWEET MALI: job queue"` puts the new
  kernel into the payload that boots, ADT and boot-args unchanged (checked byte for byte). Checked here: syntax and
  types of both kernel files against stand-in headers, the shim with Linux's DRM headers, repayload on a synthetic
  kernel. Not checked: the build, the phone.
- **What to look for after the boot:** log-area `job queue on`, `a client asks for mode 1: queued` (backboardd,
  PosterBoard), the `256 chains` lines (GPU time against wall time; "both slots at once" is overlap between programs),
  no `GPU reset`; sweetdrm.log per process. If the screen stays black or freezes: boot payload-60b again (same
  userland, old kernel), or drop an empty `/var/sweet/mali-sync-off`.

### New on 2026-11-23: Open Mapple's Metal driver on SweetMali (written, NOT built, NOT run)

- The user asked to try [Open Mapple](https://github.com/open-mapple)'s `mapple_gpu_mali` (Metal on Gallium Panfrost,
  their own AIR -> NIR). Their build of 2026-11-23 (`mapple-gpu.yml`, commit f893fed) compiles for iOS 16 and holds
  Panfrost's Bifrost v7 back end and "Mali-G52 r1"; their AIR -> Valhall compiler is opt-in and G57-only. Their bundle
  needs their kernel's MappleGPU service, so **`tools/mapple/`** gives it ours instead, with no kernel change:
  `sweet-mapple-drm.c` replaces their libdrm-xnu + vgpu (SweetMali selectors, in-process syncobjs, drmMap with kept
  mappings, IOSurface/user-memory imports through IMPORT_HOST 0x4e), `SweetMapple.m` is `SweetMTLDevice : VMDevice`
  with the metal.allow gate. The bundle's executable `SweetMapple` sits next to metal2's `SweetMTLDriver` in
  `SweetMTLDriver.bundle`; Info.plist's CFBundleExecutable chooses (back: `tools/metal/Info.plist`).
- Test boot: allow list vmprobe/mtltest/metaltest only (backboardd on the CPU), sweetroot runs vmprobe, then mtltest.
  Workflow `mapple-sweet.yml` (Mesa cached). Local check only: `clang -fsyntax-only -Wall -Wextra` of
  sweet-mapple-drm.c against their headers with stub Apple headers is clean; SweetMapple.m not compiled. See
  `tools/mapple/README.md` for what to read in the outbox.
- **Result, first boot (payload-el, 2026-11-23):** CI green at the first try (mapple-sweet), 9 files installed. mtltest
  gets `Mali-G52 r1 MC2 (Panfrost)` (class SweetMTLDevice, device in 204 ms) and passes everything: compute, render,
  import, iosurface, fetch; 100 renders at 4.03 ms each (metal2: 8.71 ms first run, 2.1 ms with its cache); cold compute
  pipeline 3470 ms (AIR -> NIR, libLLVM load), render pipeline 35 ms. Metal.framework logs "texture is not a
  MTLTextureImplementation" about once per render (not from Mapple's code; results correct). vmprobe did not start
  under sweetroot (posix_spawn failed, sweetroot printed errno 0); not needed, mtltest went through
  MTLCreateSystemDefaultDevice. Next: `tools/mapple/home/` (backboardd, backboardd.orig, PosterBoard on Mapple; takes
  effect the boot after the install).
- **Second boot (home drop, payload-el):** the small drop was installed before backboardd loaded Metal, so backboardd
  got Mapple in the install boot already. Each backboardd.orig makes its device (`Mali-G52 r1 MC2 (Panfrost)`),
  imports the framebuffer IOSurface (IMPORT_HOST 0x4b4000 ok) and a 16 KB surface, creates its buffers, then is gone
  5-10 s later, about 100 launches in a row (sweetwrap), no Home. Nothing on stderr: no exception text, no signal
  line. Driver changes (SweetMapple.m): VMTexture adopts MTLTextureImplementation (as metal2's NBTexture), and a
  watch: fatal signals with pc/lr/backtrace, uncaught exceptions, exit(), a 1 s heartbeat with the GPU job count,
  and the newest backboardd*/JetsamEvent* crash report copied to /var/tmp/sweetcrash.*.log. Artifact
  mapple-sweet-home = this driver with the home allow list.
- **Third boot (watch build):** the cause is a crash, not a kill: every backboardd dies with SIGSEGV at
  0xcca8 in `panfrost_batch_read_rsrc` <- `panfrost_get_index_buffer_bounded` <- `panfrost_draw_vbo` <-
  `vmg_cmd_draw` (CA's first indexed draws). Disassembly: 0xcca8 is batch->ctx + offset, and batch->ctx is NULL
  after `u_vbuf_get_minmax_index`: mapping the index buffer for reading flushed the batch draw_vbo was filling
  (panfrost_batch_cleanup zeroes it), and draw_vbo went on with it. That path runs only before Valhall (index
  bounds for the job-manager vertex jobs), which is why Open Mapple never meets it on the G57.
  `tools/mapple/0001-bifrost-index-bounds.patch` (applied by the workflow to their vmg_exec.c): the bounds are
  found in vmg_cmd_draw before draw_vbo takes its batch, and passed as index_bounds_valid.
- **Fourth boot (0001 patch):** backboardd on Mapple survives and the home screen icons render through the GPU (red
  rdar bar at the top gone), wallpaper still black, no animations (frames jump). 279 GPU jobs in 120 s, 22 SUBMITs
  failed (EIO): kernel log (log-area, ring decoded) `SWEET MALI: a job on slot 0 did not finish: job irq 0x10000,
  status 0x5a|0x5b, MMU irq 0, fault 0` = fragment jobs ending in ADDR_RANGE_FAULT / IMPRECISE_FAULT, no page fault.
  PosterBoard never loaded Metal in that boot. sweet-mapple-drm.c now decodes a failed chain with Mesa's pandecode
  (linked in the bundle; every buffer injected at its GPU address) into /var/tmp/sweetpandecode.<process>.*, first 6
  per process. Log-area read from Android: last 1025 blocks of dropbox.map.json's device, header SWEETLOG.
- **Sixth boot (decoder active; the fifth ran the old binary: a 15 MB drop lands after backboardd has loaded the
  driver, so a new SweetMapple takes effect the boot after its install).** Six fragment chains decoded
  (sweetpandecode.backboardd.orig.*): all full-screen 720x1604 passes into the framebuffer import (RT0 linear RGBA8
  at 0x92d0000, row stride 3072, plus an unused RT1, Color Buffer Allocation 2048, tile 256), with or without a
  preload; status 0xa005a (ADDR_RANGE_FAULT) with fault pointers 0x...520/0x...540/0x...160 inside the batch's
  descriptor buffer, or 0x5b (IMPRECISE) with no pointer. Those addresses are none of the fragment chain's
  descriptors, so they are draws: the decoder now decodes the vertex/tiler chain submitted just before the failed
  fragment chain as well (first 3 failures per process). User: everything very slow, scattered icons, lock screen
  black with no clock, backboardd restarts now and then.
- The user asked for fewer, fuller rounds. `killall` via sweetroot did not start (sweetroot's `run` failed for every
  program: the pipe could land on fds 0-2 since sweet-boot gives it no stdio; fixed, and the spawn error is printed).
  Instead SweetMapple watches its own files (executable, Info.plist, vmg.env, metal.allow) for 10 minutes in
  backboardd/PosterBoard and ends the process when one is replaced, so launchd restarts it on the new driver: one
  boot per round.
- **Seventh/eighth boots (vertex/tiler chain decoded):** every failing fragment pass samples an **AFBC** texture
  whose surface pointer is not 64-byte aligned: R8 128x1 AFBC at 0x9d20030 (twice), RGBA8 32x32 AFBC at 0xa560031;
  the other textures of those draws are null slots (Constant 0000, 1x1, no surface) or linear. Fix in this round:
  `tools/mapple/home/vmg.env` with `PAN_MESA_DEBUG=noafbc` (read by the driver from the bundle; one dropbox file to
  undo). The backboardd crash/PosterBoard: SweetMapple also copies the newest PosterBoard*.ips now.
- **Ninth/tenth boots (noafbc active, fetch99):** AFBC gone from the failing draws (textures Linear/Tiled, aligned),
  but the same full-screen passes still fail (0xa005a, fault 0x...520/0x...540; 0x5b): AFBC was not the cause.
  Every failing pass has an IDVS ("Indexed Vertex") draw whose fragment half has no varying descriptors while two
  vertex varyings are "Constant" (unused), UBO 0 and 2 null (pushed), three null texture slots (Constant 0000) plus
  one real texture. Next: `BIFROST_MESA_DEBUG=noidvs` in vmg.env (dropbox only; the driver restarts backboardd when
  vmg.env changes). PosterBoard: its newest report is the known SIGTRAP (EXC_BREAKPOINT) from an earlier boot; it does
  not load Metal now, so the black wallpaper is still the PosterBoard store problem above, not the GPU. User: the lock
  screen shows the Apple logo, the home bar, the camera circle without its glyph and an rdar code (not red).
- **Back to metal2 (2026-11-23, drop pbwrap-metal2, payload-el):** the user: "much more responsive" than Mapple, icons
  all there, wallpaper and widgets black, status bar red with rdar:45025538 (UIKit has no status bar visual provider
  for a 720-pixel-wide screen; the providers are for 828/1080/1125/1170/1242/1284, see HakiOS components/statusbar).
  **Mapple is parked**: on the G52 its fragment jobs fault (0x5a/0x5b) with AFBC off and IDVS off alike, and it is
  slower. PosterBoard got the metal2 device (8.2 s) and was started through pbwrap ("using orig": not injected)
  because every sweetroot `run` failed with EFAULT: tok[] was not NULL-terminated, so posix_spawn got garbage after
  argv. Fixed; sweetroot also has `newest DIR PREFIX DST` (copy the newest crash report). Next round: sweetroot +
  root.cmd only, so install-wrap --patch/--verify run and PosterBoard.inj gets sweetposter.dylib.
- **Payloads on the phone (checked 2026-11-23 with strings):** `payload-el.bin` = kernel up to 0133, `sweetfb_hz=30`;
  `payload-60.bin` = the same kernel, `sweetfb_hz=60`; `payload-60b.bin` (2026-11-15 10:49) = kernel **with 0134**
  ("256 jobs: GPU ... ms" log string present), `sweetfb_hz=60`. Boot-args otherwise identical: `cpus=8 sweettouch=1
  sweetkeys=1 debug=0xc serial=3 keepsyms=1 -v rd=ufsroot0 ufsroot=ios unentitled_ios_sim_launch=1 ignition_level=1
  wdt_test=no_user_checkin launchd_unsecure_cache=1 wdt=-1 sweetfb_noconsole=1 sweetfb_hz=.. sweettouchdelay=30
  sweetkeydelay=30 sweetconndelay=30 ufsrw=1 rootrw=1 sweetlog=1 ufslogsecs=5 sweetmali=3 sweetaccel=1`. From the
  pbwrap round on, boot payload-60b and read the "256 jobs" lines in log-area (GPU time vs commit-to-completion).
- metal2 + PanVK stays the working path; this is a comparison. Open Mapple's GPU page: imports refuse ranges not on a
  page (as ours), GPU job timeout 3 s, CA "detached layers" off.

### New on 2026-11-16: sweetroot and the PosterBoard trace (written, NOT built, NOT run)

- **`tools/sweetroot/sweetroot.c`** applies `/var/sweet/root.cmd` at boot: `cp [-n]`, `mv`, `rm [-r]`, `mkdir`,
  `chmod`, `write`, `touch`, `ls`, `cat`, `run PROG ARGS`, `sync`. Nothing runs unless the file's first operation
  is `apply` (dry run otherwise). Log `/var/tmp/sweetroot.log`. This turns a root experiment into one boot
  instead of a 7 minute flash plus the fastboot hang. `/var/sweet/root.cmd` arrives with the dropbox.
- **`tools/pbwrap/`** + **`.github/workflows/pbwrap.yml`**: `pbwrap` stands in for
  `/Applications/PosterBoard.app/PosterBoard` and execs `PosterBoard.inj` = `PosterBoard.orig` with
  `LC_LOAD_DYLIB /usr/lib/sweetposter.dylib` added by `install-wrap --patch` (which also fixes the first page's
  code-signature hash), then checked with `install-wrap --verify`; both print their result and root.cmd keeps it
  in the log (`patch: -2` = no room for the load command, `verify` negative = signature still differs), and
  sweetroot now drains a child's stdout/stderr into its own log for exactly this. After two quick crashes it runs `.orig`. Kill switch `/var/sweet/noinject`.
  `sweetposter.dylib` logs (a) the string handed to BaseBoard's `_bs_set_crash_log_message` - the assertion text
  that never reaches the `.ips` - and (b) every `rename`/`renamex_np`/`fsync`/`mkdir`/`rmdir`/`unlink`/`fopen` on
  poster and Preferences paths, with errno. Log `/var/tmp/sweetposter.log`.
- Boot order (`tools/pbwrap/sweet-boot.list`): `sweetroot`, `install-wrap`, `sweetsvc`, `&sweetaccel-d`,
  `&sweetfs`.
- Local check only: `gcc -fsyntax-only -Wall -Wextra` is clean on all three sources. The iPhoneOS build is the
  `pbwrap` workflow (macos-15, Xcode 16); its artifact is a drop tree for `tools/sweetboot/pack-dropbox.py`.

## Agent handoff / active work (2026-10-15, superseded)

### >>> UPDATE 2026-10-18 (read first, then the 10-17 handoff below) <<<

**STATE at end of 2026-10-18 (evening):**
- On the phone: userdata = **image v15** (`/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v15.img/.simg`; = v14 + `/private/var/preferences/SystemConfiguration/preferences.plist` with one network service "USB Ethernet": Interface DeviceName ue0 Type Ethernet, IPv4 Manual 192.168.7.2/24 router 192.168.7.1, DNS 1.1.1.1 8.8.8.8, set "Automatic" as CurrentSet). Fallback image v14 (v12/v13 deleted).
- Kernels: **0078** = all 8 cores (`cpus=8`, cpu6/7 = A76, homogeneous SMP; mkadt now emits 8 CPU nodes; ADT `shim/out/sweet-0078hi.adt`); **0079** = display off/on via IOMFB selector 12 kern_RequestPowerChange(state) (fade over 6 vsyncs, then black; verified: power button gives "SWEET FB: display off/on"); **0080** = `SWEET NET: <proc> route add/delete/change ...` and `... add/delete address ...` trace (built, `shim/out/shim-boot-0080s.img`, NOT booted yet).
- **Internet over USB: not working yet.** Host side is ready (temporary iptables: FORWARD accept for 192.168.7.0/24 + MASQUERADE, comment "ios-sweet"; lost on host reboot). With v15 the phone sent no DNS and no outbound traffic (only mDNS/ARP) -> configd probably did not apply the service (or did, without default route/DNS). Next: boot 0080s on v15, watch `SWEET NET` lines (does configd add 192.168.7.2 / default route on ue0?). If configd ignores ue0 (not an IOKit IONetworkInterface; configd 1241.140.6 source in `research/configd-1241`, SCNetworkInterface createInterface needs IONetworkInterface -> controller (IOMACAddress, SelfNamed) -> bus), add IOKit stand-ins and/or rename the ifnet to en*.
- Live log listener (`nc -ukl 5140`) may still be running, writing `logs/live-0078s.txt`.

**LIVE LOG over USB (0077, boot 0077s): no more recovery round-trips.** Boot an image with `sweetusb=2`, run `tools/sweet-usbnet.sh logs/live-NAME.txt` on the PC: it waits for the phone's CDC-ECM interface, sets 192.168.7.1/24 (sudo) and prints/saves the kernel console the phone streams every 100 ms as UDP to 192.168.7.1:5140 (starts with the last 64 KiB). `ping 192.168.7.2` checks the link. Current image: `shim/out/shim-boot-0077s.img` (kernel 0077, ADT sweet-0069hi, cpus=6, sweetfb_noconsole=1, sweetfb_hz=30, sweetusb=2). The recovery pull (`tools/sweet-log-pull.sh`) is still the way after a panic/hang before USB comes up.

**🎉 USB networking works (boot 0076s, 18:24 local): `ping 192.168.7.2` from the PC answers in ~1 ms, 0 % loss (200-packet burst, 1500-byte frames, 512/1024-byte frames).** 0075: CDC-ECM function (bulk 0x81/0x01, interrupt 0x82 NETWORK_CONNECTION; host MAC 02:00:5e:77:ee:01) + kernel ethernet ifnet `ue0` (legacy output, header strip like if_fake) with 192.168.7.2/24 set from the kernel (proto_plumb + SIOCAIFADDR on an in-kernel socket). 0076: received frames into one cluster mbuf (mbuf_allocpacket gave a first mbuf of length 0 -> panic "Failed mbuf validity check: len -14"). Host side (Linux cdc_ether, interface `enp0s20f0u3u1`): `nmcli dev set IF managed no; sudo ip addr add 192.168.7.1/24 dev IF; sudo ip link set IF up`. Boot image `shim/out/shim-boot-0076s.img` (`sweetusb=2`). iOS itself does not see ue0 yet (configd needs an IONetworkInterface in IOKit).

**USB device mode works (boot 0074s, 17:45 local): the host enumerates the phone at high speed as `1209:0001 ios-sweet "Sweet iOS (USB bring-up)"`.** 0072 read-only probe: ABL leaves the USB30_PRIM GDSC and all 7 USB clocks on, DWC3 v3.20a (GSNPSID 0x5533320a) in device mode (GCTL 0x00112000), halted (DCTL RUN_STOP 0, DSTS 0x00d3de04), event buffer still at ABL's 0xfdfc8000, QUSB2 PHY alive. 0073 (`sweetusb=2`): DCTL soft reset, own event buffer (polled, interrupt masked), ep0 DEPSTARTCFG/SETEPCONFIG/SETTRANSFRESOURCE, setup TRB, RUN_STOP; control-transfer state machine as Linux ep0.c; descriptors: vendor class, no data endpoints. It ran but no event came: **0074** forces the VBUS session in the Qualcomm wrapper (QSCRATCH 0xa6f8800: HS_PHY_CTRL |= UTMI_OTG_VBUS_VALID(20)|SW_SESSVLD_SEL(28), SS_PHY_CTRL |= LANE0_PWR_PRESENT(24), as Linux dwc3_qcom_vbus_override_enable) -> connect + enumeration. Image `shim/out/shim-boot-0074s.img`. Black Phone app: main thread waits in -[VMVoicemailManager fetchAccounts] (sync XPC; voicemail needs the modem).

**Navigation works (boot 0071s on v14, log `logs/boot-0071s.txt`):** swipe up from the bottom edge returns to the home screen; app switcher works. Two fixes: **0070** pid_hibernate (syscall 435 was nosys on the macOS config -> SIGSYS killed SpringBoard in -[SBToAppsWorkspaceTransaction _didComplete] when an app left the foreground; the only CONFIG_EMBEDDED-only entry in syscalls.master); **0071** touches starting within 48 px of an edge carry kIOHIDDigitizerEventFromEdgeTip (UIKit `_UIEventHIDTouchEdgeTypeForHIDEvent` reads the digitizer EventMask 0xb0007 bits 0x800/0x1000/0x2000/0x40000). Diagnosed, not fixed: Settings (Preferences) SIGTRAP in PodcastsUI func_1cdc47c58: force-unwrap of `URL.volumeTotalCapacity` (nil on our HFS+ root). Phone/Photos/Messages show black (MobilePhone launches, no crash) - next: stack samples via boot-arg `sweetsample=MobilePhone,MobileSlideShow,MobileSMS,SpringBoard` (image `shim/out/shim-boot-0071s.img`).

**🎉🎉 MILESTONE 2026-10-18 ~15:30 local: iOS 16.7 SPRINGBOARD HOME SCREEN ON THE PHONE** (boot `shim/out/shim-boot-0069s.img` = kernel 0069 + ADT `shim/out/sweet-0069hi.adt`, image **v14**; log `logs/boot-0069s-v14-HOMESCREEN.txt`). Home screen with a few apps, Settings opens, Control Center / lock screen / notification center work, touch + buttons work, 6 A55 cores (`cpus=6`), `sweetfb_noconsole=1 sweetfb_hz=30`. Known issue: cannot leave Settings (home gesture / AssistiveTouch home do nothing) - to investigate.
What it took today (in order): 0058 HID services (Apple IOHIDFamily-1915 user client), 0059 iPhone X identity (hw.product etc.), 0060 SPMI keys + GENI touch, 0061 1125x2436 presented display, 0062 RPMh L11C touch power + IOPMPowerSource battery, 0063 GENI FIFO packing (Goodix GT9896), 0064 PRIV_WORK_INTERVAL grant (SpringBoard "Failed to create work interval"), 0065 SMP via PSCI (6 A55), 0066 crash map regions, 0067 console mute without cons_ops write, 0068 IOSurface lookup of an already-mapped surface returns base -1 (backboardd snapshot crash), 0069 UFS log flush 10 s. Image v13: CommCenter removed from launchd.plist, BKNoWatchdogs. **Image v14** = v13 + Setup skipped (`/var/mobile/Library/Preferences/com.apple.purplebuddy.plist` SetupDone/SetupFinishedAllSteps true, SetupVersion 11, daemonizeNeedsToRun false; purplebuddy.notbackedup mini-buddy flags false; managedconfiguration.notbackedup LockdownActivationIndicatesCloudConfigurationAvailable false; springboard MCForceShowCloudConfigurationUI false) + mobileactivationd data ark seeded (`/private/var/containers/Data/System/D90C94C4-F94E-4FCF-8A28-A93BE3846D8E/Library/internal/data_ark.plist`, -ActivationState Activated etc.) + MediaToolbox D22/D221/Default SubServerConfiguration StartRecorderServer=false (mediaserverd crash loop: portrait-filter prewarm called NULL GL). **Activation:** ADT /chosen certificate-production-status 0, effective-production-status-ap 0, certificate-security-mode 1, effective-security-mode-sep 1 -> mobileactivationd's native Hactivation branch (Codex `codex/activation/report.md`; alternative 4-byte daemon patch documented there). Fallback image v13; v12 deleted.

**🎉 TOUCH WORKS (boot 0063u on image v13, 2026-10-18 ~13:15 local):** tapping (i) on Setup's Hello opens the device-info sheet; swipe-up is recognised (spinner, then back to Hello - under investigation). Chain: RPMh L11C vote (0062, `bsd/dev/sweet_rpmh.c`) -> GT9896 @0x5d on GENI SE7 (0063 fixed FIFO packing: register address went out byte-swapped) -> sweet_hid_touch -> SweetHIDTouch -> backboardd. Battery icon OK (0062 SweetBattery IOPMPowerSource, static 100 %). **Image v13** (= v12 + CommCenter jobs removed from launchd.plist + `BKNoWatchdogs`=true and `FBLaunchWatchdogExceptions{com.apple.purplebuddy:100}` in /var/mobile/Library/Preferences/com.apple.springboard.plist): Setup no longer killed by the scene-create watchdog (it blocked in CoreTelephony getSubscriptionInfo -> CommCenter, Codex `codex/setup/report.md`; that report also lists how to skip Setup: SetupDone/SetupFinishedAllSteps/SetupVersion=11 in com.apple.purplebuddy.plist + activation check). v9 deleted, fallback = v12. Input latency ~1 min with 1 CPU -> Codex task 11 = SMP via PSCI (`codex/smp/`).

**INPUT WORKS (boot 0060u on a freshly flashed v12, log `logs/boot-0060u.txt`):** power, volume up, volume down reach iOS (PMIC -> sweet_keys.c -> SweetHIDButtons -> backboardd). Power locks/unlocks (screen "off" shows the kernel console because the panel never really turns off). **Device identity fixed: iPhone X** (home indicator, Face-ID-style Setup). Earlier test (0059u, `sweethidtest=15` fake Home presses) advanced Setup from Hello to the language list.
- **0058** HID: `iokit/Kernel/arm/hid/`: IOHIDEventServiceUserClient + IOHIDEventServiceQueue + IOHIDEvent compiled UNCHANGED from Apple IOHIDFamily-1915.140.3 (= exact version of the iOS 16.7 IOHIDLib, clone in `research/iohid-1915`) over our minimal IOHIDEventService (SweetHID.cpp: SweetHIDButtons consumer page 0x0C power 0x30 / vol 0xE9/0xEA / menu 0x40; SweetHIDTouch digitizer collections). C hooks `sweet_hid_key(key, down)` (0 power, 1 vol+, 2 vol-, 3 home) and `sweet_hid_touch(finger, down, x, y)`. HID logs go to IOLog. Boot-arg `sweethidtest=N` = fake Home press every N s.
- **0059** identity: hw.machine/hw.model/hw.target/hw.product from the ADT (macOS-config kernel used to answer "iPad8,6"/"Redmi Note 10 Pro"). mkadt: root compatible `D22AP|iPhone10,3|xiaomi,sweet|...`, model iPhone10,3, target-type D22, `/product` copied from the real D22AP device tree (`research/ipsw-x/d22ap.adt`, extracted from the IPSW, NOT in git), `/buttons home-button-type 2`. Codex report `codex/mg/report.md`: MG ProductType = sysctl **hw.product** (unrecognized -> iPod), HWModelStr = hw.target, HomeButtonType = `/buttons/home-button-type`; disk cache `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist` (keyed by build + UUID only -> stale iPod answers survived; reflashed clean v12 to clear it).
- **0060** drivers by Codex (`codex/input/hw-report.md`): `bsd/dev/sweet_keys.c` (SPMI arbiter v5 observer reads, PON 0x810 bits KPDPWR/RESIN SID0, PM6150L GPIO2 SID4 0xc110; works), `bsd/dev/sweet_touch.c` (GENI SE7 I2C @0xa84000, starts 45 s after boot). Touch result: SE7 fw ok (proto 3) but **0x5d and 0x38 both time out -> touch IC unpowered** (L11C LDO needs an RPMh vote). Codex task 8 = RPMh client (`codex/rpmh/`), task 7 = battery (`codex/battery/`).
- **0061** (CI 39117078444): red status bar "rdar:45025538" = UIKit "No status bar visual provider for screen" (360x800 pt is no real iPhone). AppleCLCD now presents **1125x2436** (iPhone X) and shows the centered 1080x2400; touch mapped the same; ADT canvas 1125x2436. `sweetfb_native=1` reverts.
- Images: `shim/out/shim-boot-0060b.img` (0060 + /buttons ADT `sweet-0060hi.adt`). Next: 0061 image with ADT from current mkadt.

### >>> HANDOFF 2026-10-17 late (read this first) <<<

**STATE: iOS 16.7 Setup.app "Hello" screen is ON THE PHONE** (boot `shim/out/shim-boot-0057u.img` on image v12). Photo `/run/media/dipa/android/ios-sweet-work/MILESTONE-setup-hello-2026-10-17.jpg`. SpringBoard + backboardd + Setup run; nothing crashes in the GUI path. Remaining crash/relaunch loops: installcoordinationd (should be fixed by 0057, unverified), mediaserverd (VirtualAudio removed in v12, unverified), mobileactivationd (~100/boot, not analysed), bluetoothd + fairplayd.H2 relaunch constantly (no hardware).

**What is on the phone now:** userdata = image **v12** (`/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v12.img` + `.simg` + `.sha256`; v9 kept as fallback, v8/v10/v11 deleted or superseded). Kernel **0057** (`xnu/out-0057`, CI `39067532732`). ADT **`shim/out/sweet-0057hi.adt`** (QEMU twin `research/q0057-hi.adt`). Boot image **`shim/out/shim-boot-0057u.img`**. Boot args: `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress rd=ufsroot0 unentitled_ios_sim_launch=1 ignition_level=1 wdt_test=no_user_checkin ufsrw=1 rootrw=1 launchd_unsecure_cache=1 wdt=-1`.

**Build a phone image** (kernel K, ADT A): `python3 tools/mkpayload.py $K $A shim/out/payload-X.bin --cmdline "$B" && (cd shim && ./build.sh ../shim/out/payload-X.bin && cp out/shim-boot.img out/shim-boot-X.img)` then check `python3 tools/unpack_bootv2.py shim/out/shim-boot-X.img shim/out/check-X && cmp shim/out/check-X/ramdisk shim/out/payload-X.bin`. QEMU smoke test: `python3 tools/mkpayload.py $K research/q0057-hi.adt $S/csq/payloadX.bin --ramdisk $S/csq/root-fork.img --cmdline "debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress rd=md0"` + `PATH=~/swift/usr/bin:$PATH python3 tools/qemu-sweet.py ... --secs 40 --kernel $K --fail-on-panic` (S = scratchpad; root-fork.img lives in the session scratchpad csq/ dir and may be gone in a new session).

**Kernel workflow:** edit `research/bt28/xnu/...` (keep the pre-edit copy in `research/preNNNN/`), syntax check `python3 tools/xnu-cc.py research/run28.log research/bt28 <file>`, make `xnu/patches/NNNN-*.patch` with `diff -u pre bt28 | sed` path rewrite, add new/changed files to `research/check-patch-order.py` list, run it (must say applied + MATCH), commit + push -> GitHub Actions `xnu` builds (~8 min) -> `gh run download <id> -R dipa-studio/ios-sweet -n xnu-kernel -D xnu/out-NNNN`. **Repo is PUBLIC since 2026-10-17** (private macOS runner minutes ran out: "recent account payments have failed"); public = free runners. Commit trailer: only `Co-Authored-By: dipa-studio <183933817+dipa-studio@users.noreply.github.com>`.

**Phone workflow (user does buttons, Claude runs commands):**
- Boot test kernel: phone in fastboot -> `fastboot boot shim/out/shim-boot-X.img`. NEVER `fastboot getvar`.
- **Read logs WITHOUT filming:** after a test the user holds Power+VolDown -> fastboot -> `fastboot boot recovery/recovery.img` (OrangeFox, temp) -> wait for `adb shell true` -> `tools/sweet-log-pull.sh /run/media/dipa/android/ios-sweet-work/logs/<name>.txt` (reads the 4 MiB console ring the kernel keeps in the last 1025 blocks of userdata; patch 0047). Then `adb reboot bootloader` brings the phone back to fastboot without the user.
- **Flash a root image:** `fastboot flash -S 512M userdata <img>.simg` (7 min, 25 chunks). After a big flash the Xiaomi ABL fastboot hangs: next `fastboot boot` stalls at "Sending" -> the USER must re-enter fastboot by hand (Power+VolDown). Do not retry commands against the hung ABL. A flash right after `adb reboot bootloader` once failed on chunk 1 (USB protocol error): just retry. User must NOT unplug during flash (once interrupted at 25/25 -> reflash).
- **Edit the phone root without reflashing (same-length only):** find the file's raw offset in the local image (it is one extent; search the image for its first 4 KiB), compare with `adb exec-out dd if=/dev/block/sda34 ...`, then `adb push` changed 4 KiB blocks and `dd of=/dev/block/sda34 seek=... conv=notrunc,fsync`, read back. Recovery kernel has no hfsplus.
- **Pull the whole phone root** (12 min): `adb exec-out "dd if=/dev/block/sda34 bs=1048576 count=16384" > img`; mount ro with udisksctl or `sudo mount -t hfsplus -o loop,ro`. To write into a pulled image: `sudo fsck.hfsplus -fy` first (volume is never cleanly unmounted -> Linux mounts ro even with -o force), then `sudo mount -t hfsplus -o loop,force`.
- Making images: copy latest img with `cp --sparse=always`, mount rw with force, change, `sync; umount`, `sha256sum`, `img2simg`. Keep only the latest image + one fallback on the SSD (/home is ~98% full; big work files live in `/run/media/dipa/android/ios-sweet-work/`, old kernels/images archived in `.../ios-sweet-work/archive/`).

**Diagnostics built into the kernel (all SWEET-only):** persistent console log (0047, boot-arg sweetlog=0 off; flush every ~1 s); `|name| text` copies of /dev/null writes for processes in `sweetnull` (default backboardd,SpringBoard; 0048); `IOK name:` IOKit lookup/open trace for `sweetiolog` (default backboardd,SpringBoard; 0049/0054, 400 lines max); `SWEET Sandbox: proc op N` (0050); `STR ...` heap text dump on SIGABRT/SIGTRAP for `sweetscan` (default backboardd,SpringBoard; 0051/0053) - this is how NSException/BSAssert reasons were found; `SMP name tN pc .. bt ..` user stack sampler for `sweetsample` (default SpringBoard,backboardd; first at 90 s then every 120 s, 40 samples, 16 frames; 0054/0055); `SWEET FB: N swaps` every 1000 swaps; `CRASH name ...` crash reports (0043/0044). Symbolicate cache addresses with `ipsw dyld a2s research/dsc/dyld_shared_cache_arm64 <addr - slide>`; main-binary addresses: addr - mh + 0x100000000.

**Patches added today (0046-0057, all CI-built):** 0046 IOSurface (IOCoreSurfaceRoot) + IOMobileFramebuffer (AppleCLCD on /arm-io/disp0) + arm-io nubs; 0047 persistent log; 0048 /dev/null tee; 0049 IOKit trace; 0050 permissive "Sandbox" MAC policy; 0051/0053 heap text on crash; 0052 RENAME_SWAP via exchangedata on HFS; 0054/0055 sampler, swap counter, AKS selectors 35 (extended device state = 17) and 101; 0056 panel copy from the vsync timer at 10 Hz (sweetfb_hz) instead of every swap; 0057 no config_ext_resolver (ACL group entries resolve without memberd). ADT (tools/mkadt.py): /arm-io/disp0, /chosen/display-scale 3, /chosen/unique-chip-id (synthetic 0x5357454554000001) + chip-id 0x8015 -> IOPlatformUUID A9683613-3704-53F2-95D0-98A8FB574E78. Image v9-v12: /private/var/containers/{Bundle,Data/System,Shared/SystemGroup,Temp}; launchd.plist StandardOut/ErrorPath renamed to ...PatX (pointing jobs at /dev/console stops them launching: EACCES); v12: LastSystemVersion=20H392 in plain /var/mobile/Library/Preferences/com.apple.migration.plist (stops the 1-hour data migration that ran every boot), VirtualAudio.plugin moved to /Library/Audio/Plug-Ins/HAL.disabled/.

**Codex helper** (`codex exec --skip-git-repo-check -m gpt-6.1-sol -c model_reasoning_effort=high -s workspace-write -C /run/media/dipa/android/ios-sweet-work/codex -o OUT "$(cat task.md)" < /dev/null`, run detached with setsid nohup; config already defaults to gpt-6.1-sol high). Reports in `/run/media/dipa/android/ios-sweet-work/codex/`: mediaserverd-report.md, installcoordinationd-report.md (-> 0057), ufs-performance.md (ranked UFS speed plan), **ufs/0058-sweet-ufs-faster.patch** (READY, not yet applied: ufslogsecs default 10 s log flush batching, optional ufscache=1 directional cache ops, optional ufswait=1 spin-then-sleep; syntax-checked, host-stub verified; see ufs/README.md). Apply it as patch 0058 after review.

**Claude safety-classifier note:** several messages about QuartzCore renderer selection / writing an HFS reader tool were cut off by an automatic classifier (false positives, user agrees). Keep those topics short or let them be; they are not blockers now (rendering already works).

**NEXT STEPS (in order):**
1. **Input** (Setup stuck on Hello): touch + power + volume as IOHIDEventService/IOHIDDevice services backboardd matches (log shows backboardd matching IOHIDDevice with DeviceUsagePairs and IOService with HIDServiceSupport=true). Phone hardware: Goodix/Focaltech touch over I2C/SPI (check live DT `dtb/`), buttons via PMIC (pon) and GPIO keys. Start with a fake HID service (e.g. power button via a timer or boot-arg) to learn the ABI, then real drivers.
2. **Device identity**: MobileGestalt reports iPod + Home button. Add /product node / product-type (iPhone10,3, D22AP), device class iPhone, home-button-less (Face ID) properties in mkadt; find exact MG keys (MGIOMFBSupport.c, `IODeviceTree:/product` lookups seen in backboardd trace).
3. **Battery**: AppleSmartBattery/IOPMPowerSource style service (status bar shows empty red battery).
4. Apply Codex 0058 (UFS speed), consider cpus>1, check whether installcoordinationd/mediaserverd loops are gone, analyse mobileactivationd.
5. Hide kernel console over the GUI when not debugging: boot-arg sweetfb_noconsole=1 (but then panics are not on screen).

- **🎉 MILESTONE: iOS GUI ON THE PHONE - Setup.app "Hello" screen (2026-10-17 ~21:30 UTC, boot 0057u on image v12).** Photo: `/run/media/dipa/android/ios-sweet-work/MILESTONE-setup-hello-2026-10-17.jpg` (animated "dobar d(an)" hello lettering, status bar "iPod" + battery icon, bottom "Pritisnite Home za otvaranje" = "Press Home to open" (locale hr), (i) button). Rendered by iOS 16.7 SpringBoard/Setup through CoreAnimation -> backboardd -> kernel IOSurface (IOCoreSurfaceRoot) -> kernel AppleCLCD swaps -> ABL panel memory. What made it: data migration finally skipped (v12: `LastSystemVersion` 20H392 in the plain `/var/mobile/Library/Preferences/com.apple.migration.plist`; ADT `/chosen/unique-chip-id` + `chip-id` for IOPlatformUUID), 0057 (no ext resolver -> ACL containers work), plus everything before (0046 display/IOSurface, 0050 Sandbox policy, display-scale 3, containers dirs, RENAME_SWAP, AKS 35/101, 10 Hz present).
  **Missing (next work, in rough order):**
  - **Input: no touch, no power button, no volume buttons** (no HID drivers; backboardd looks for IOHIDDevice / HIDServiceSupport services). Setup is stuck on "Hello".
  - **Device identity: it thinks it is an iPod with a Home button** (status bar "iPod", "Press Home to open"): MobileGestalt has no product/model identity (no /product node, product-type, etc.) - give it iPhone10,3 / home-button-less (Face ID class) identity.
  - **No battery detection** (no battery/charger/PMIC service; status bar battery shows empty/red).
  - Locale came up Croatian (hr) - harmless.
  - Performance: cpus=1, polled UFS (Codex UFS patch in progress: `codex/ufs/`), backboardd presents at 60 Hz.
- **README refreshed (2026-10-17):** read the full notes and updated the public overview through patch 0045, v7 hardware observations and prepared v8 diagnostics. Documents real Apple userspace, the missing display/IOSurface GUI work, limited security services, highmem, persistent userdata root, current tooling and build examples. Documentation only; no kernel build, tests, flashing or phone boot performed.

- **v11 still migrated (boot 0056u, 20:32 UTC, `logs/boot-0056u-v11.txt`).** On iOS kCFPreferencesCurrentHost lands in the plain plist: all DMEnvironment setters (setLastBuildVersionPref, setUserDataDispositionPref, ...) use CurrentHost and the phone's `/var/mobile/Library/Preferences/com.apple.migration.plist` holds DMUserDataDisposition; datamigrator's XPC service runs with `_RoleAccount: mobile`. **Image v12** = v11 + `LastSystemVersion` = 20H392 added to that plain `com.apple.migration.plist` (keeps DMUserDataDisposition, 501:501 0600) + `/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin` moved to `/Library/Audio/Plug-Ins/HAL.disabled/` (Codex: stops the mediaserverd SIGSEGV loop; untested). **installcoordinationd loop explained (Codex `codex/installcoordinationd-report.md`):** os_crash "Failed to create data directory" EACCES for `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.installcoordinationd/Library/InstallCoordination`: `Library`/`Library/Caches` in the container are ACL-only (uid/gid 0xfffffffe, mode 0000, ACE for group GUID ...012B = gid 299 systemusers); with `config_ext_resolver` the kernel asks an identity resolver (memberd/opendirectoryd) that iOS does not run -> EWOULDBLOCK -> ACE skipped -> EACCES. **Patch 0057**: drop config_ext_resolver from FILESYS_BASE (compatibility UID/GID<->GUID mapping is used instead), likely fixes other ACL-protected containers too. Codex task 3: UFS driver performance design (`codex/ufs-performance.md`).
- **mediaserverd SIGSEGV loop explained (Codex report `/run/media/dipa/android/ios-sweet-work/codex/mediaserverd-report.md`):** the fault (FAR 0x390) is in the HAL plug-in `/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin/VirtualAudio` (ApplyBeamFormerPreference <- VirtualAudio_PlugIn::SetPropertyData <- HALS_AHPPlugIn::ObjectSetPropertyData <- AudioObjectSetPropertyData <- MediaExperience vaemVADSerializationListener): the default virtual audio device ('vdef', VirtualAudioDevice_Default) does not exist (no audio hardware/driver, no /product/audio). Proposed workaround for GUI bring-up: move VirtualAudio.plugin out of /Library/Audio/Plug-Ins/HAL/ in the next root image (untested). v11 reflashed OK after an interrupted flash (USB unplugged at chunk 25/25). Codex task 2: installcoordinationd crash loop.
- **ROOT CAUSE of the endless migration: no IOPlatformUUID (2026-10-17).** datamigrator's `-[DMMigrator isMigrationNeededWithBuildVersion:lastBuildVersion:clientPID:]` gets lastBuildVersion from `-[DMEnvironment lastBuildVersionPref]` = `CFPreferencesCopyValue("LastSystemVersion", "com.apple.migration", kCFPreferencesCurrentUser, kCFPreferencesCurrentHost)` -> a ByHost file. The phone had `/var/mobile/Library/Preferences/com.apple.migration.plist` (only DMUserDataDisposition) and NO `Preferences/ByHost` directory at all. On arm XNU publishes IOPlatformUUID (gethostuuid) only from `/chosen/unique-chip-id` (8 bytes) + `/chosen/chip-id` (4 bytes) (IOPlatformExpertDevice::generatePlatformUUID, called from IOPlatformExpert::start); the SWEET ADT had neither, so every CurrentHost preference write failed. Fix: mkadt adds `unique-chip-id` = 0x5357454554000001 (synthetic) and `chip-id` = 0x8015 -> UUID `A9683613-3704-53F2-95D0-98A8FB574E78` (same SHA1 namespace computation as the kernel). ADT `shim/out/sweet-0057hi.adt`, boot image `shim/out/shim-boot-0056u.img` (0056 kernel + 0057hi ADT, QEMU OK). **Image v11** = v10 + `Preferences/ByHost/com.apple.migration.<UUID upper and lower>.plist` {LastSystemVersion: 20H392} (501:501, dir 0755 files 0600). Flashing v11 2026-10-17 ~20:10 UTC. Codex (gpt-6.1-sol high) analysing the mediaserverd SIGSEGV loop in `/run/media/dipa/android/ios-sweet-work/codex/` (report `mediaserverd-report.md`).
- **v10 did NOT stop the migration (boot 0056n on v10, 19:18 UTC, `logs/boot-0056n-v10.txt`):** datamigrator + migrationpluginwrapper ran again, backboardd drew the progress UI (13000+ swaps in ~5 min). So `com.apple.DataMigration.plist`/LastSystemVersion is not the deciding input. What is known about the decision (datamigrator XPC service `DataMigration.framework/XPCServices/com.apple.datamigrator.xpc/com.apple.datamigrator`, strings): `Migration sentinel present. Migration necessary.` (sentinel `/private/var/datamigrator/migrate`, created and removed by datamigrator itself; absent in v10), `System build version changed from %@ to %@. Migration necessary.` / `...unchanged... not necessary`, `Disposition dictionary with build version %@ is out of date relative to current build version %@`, `SyntheticDidUpgrade`, DMUserDataDispositionManager; previous build source not found yet (not in the binary's plain strings; likely in DataMigration.framework's DMUserDataDispositionManager / preferences domain `com.apple.migration`). backboardd calls `DMPerformMigrationIfNeeded` and holds SpringBoard in `checkInAndWaitForDataMigration` until it returns. NEXT: find where the previous build version / disposition dictionary is stored (disassemble DataMigration.framework DMUserDataDispositionManager + datamigrator's isMigrationNeeded path), write it into the image; or get datamigrator's os_log out (OS_ACTIVITY_DT_MODE needs a launchd env change).
- **Data migration never records completion -> skip it (image v10, 2026-10-17).** Boot 0056n (18:16 UTC, `logs/boot-0056n.txt`, 30 min): 10 Hz panel copies, backboardd still presents at ~60 Hz (107k swaps), SpringBoard still in `BKSSystemShellService _checkIn` at sample 14. Every migration run takes 1+ hour on cpus=1 and repeats each boot. DataMigration decides from `/var/mobile/Library/Preferences/com.apple.DataMigration.plist` key `LastSystemVersion` (vs ProductBuildVersion 20H392); the pulled phone root (21:01 local) had NO such file. **v10** = that pulled phone state + fsck.hfsplus -fy (volume was marked not cleanly unmounted -> Linux mounts it read-only even with -o force; fsck found only hard-link counts + minor volume header, repaired) + `com.apple.DataMigration.plist` {LastSystemVersion: 20H392} (501:501 0600). `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v10.img` (+ .sha256, .simg); v8 files deleted, v9 kept as fallback.
- **Repo made PUBLIC (2026-10-17, user request) so GitHub-hosted macOS runners are free:** the 0056 CI run was refused ("recent account payments have failed or your spending limit needs to be increased"). Checked before: no device dumps, serials, IMEI or Apple binaries in the history (.gitignore keeps backup/, dtb/, recovery/, research/ out); commit author emails are public now. 0056 rerun `39056660104` passed -> `xnu/out-0056`, QEMU OK, image `shim/out/shim-boot-0056n.img` booted 18:16 UTC.
- **Boot 0055n (17:16 UTC, ~65 min, `logs/boot-0055n.txt`): migration bar reached 99% in ~30 min (was ~60), then crawled.** Root cause of the slowness: backboardd presents the progress UI at ~58 Hz (**167,000 swaps in ~48 min**) and AppleCLCD copied the full 10 MB frame into the panel on every swap -> ~600 MB/s memcpy on the single CPU (cpus=1), starving everything (polled UFS I/O too). Sampler (16 frames): **SpringBoard waits in `-[BKSSystemShellService _checkIn]`** (synchronous BSXPC call to backboardd, from FBSystemShellInitialize <- SBSystemAppMain) - backboardd holds the system shell check-in until the data migration ends, so the migration is the gate to SpringBoard UI. **Patch 0056**: swap only records the latest swap record; the vsync timer copies it to the panel every 60/sweetfb_hz ticks (default 10 Hz); `SWEET FB: N swaps` every 1000.
- **Boot 0054n (16:53 UTC, ~12 min, `logs/boot-0054n.txt`, patch 0054 sampler):** the data migration runs AGAIN on every boot (it completed once in the 0053s run) - completion is not being recorded. backboardd keeps swapping the progress UI (3700+ swaps in ~10 min, `SWEET FB: N swaps`). Sample during migration: SpringBoard main thread blocked in a synchronous XPC call (`mach_msg2_trap <- dispatch_mach_send_and_wait_for_reply <- xpc_connection_send_message_with_reply_sync <- -[BSXPCServiceConnectionMessage _sendSynchronously:] <- BSXPCServiceConnectionProxy ...`). Unsupported AKS selectors seen: 101 `aks_assert_consume`, 93 `aks_get_internal_info`, 34 `_aks_stash_load` (datamigrator), **35 `aks_get_extended_device_state`** (SpringBoard, chronod, remindd, searchd, symptomsd...). **Patch 0055**: AKS 35 answered like 17 (same DER device state), 101 succeeds; sampler backtraces 16 frames, 40 samples (~80 min).
- **MILESTONE: FIRST iOS PIXELS ON THE PANEL (boot 0053s long run, 15:33 UTC, ~60 min; photos IMG_20261017_183029/183222/183419; log `/run/media/dipa/android/ios-sweet-work/logs/boot-0053s-long.txt`, 407 KB, 1428 flushes).** The iOS data-migration boot screen (Apple logo + progress bar) was shown and the bar advanced to full in ~60 minutes. It is drawn by **backboardd through our kernel display path**: `SWEET SURF: backboardd create id 2/3 1080x2400 fmt 0x42475241 (BGRA) bpe 4 bpr 4352 size 10452992 keys 11`, IOSurface sels 9, 27, 5, 34 and traps 2/3 (lock/unlock), IOMFB SwapBegin (4) / SwapEnd (5, 1132-byte struct) / GetLayerDefaultSurface (3) / 68 / 55, then `SWEET FB: swap N layer 0 surface 2|3 1080x2400 ... a 0,0 1080x2400 b 0,0 1080x2400` alternating (double buffering; only the first 16 swaps are logged). Triggered by `com.apple.datamigrator` (AKS sels 101/93/34 return unsupported) and `com.apple.migrationpluginwrapper`. Probably ProgressUI-style CoreGraphics drawing into IOSurfaces (no GPU used). After the migration: SpringBoard and backboardd stay up (exec once each, no crash), nothing new drawn; crash loops only for mediaserverd, installcoordinationd, mobileactivationd (~108 each in the hour); bluetoothd and fairplayd.H2 relaunch constantly (no hardware). Kernel console text overlays the image (sweetfb_noconsole=1 would hide it).
- **MILESTONE: SpringBoard and backboardd both stay up (boot 0053s on v9, 15:29 UTC, `logs/boot-0053s.txt`).** With /chosen/display-scale = 3: `exec SpringBoard` once, `exec backboardd` once, no CRASH for either; MobileGestaltHelper reads IOMFB size/dot pitch; backboardd opens AppleCLCD (sels 57,15,22,29,33,79,74 as before). No IOSurface creates and no swaps: backboardd keeps polling `IOProviderClass IOAcceleratorES` (-> 0 found) and AGXAccelerator/IOAcceleratorESLegacy - no GPU, so no CoreAnimation renderer yet. Log goes quiet after ~47 s (only 47 flushes): the system idles. NEXT WALL: CoreAnimation rendering without a GPU (CPU path) so the window server produces frames.
- **SpringBoard's invalid mode = scale 0 (boot 0053n, 15:19 UTC, `logs/boot-0053n.txt`, heap scan):** `FBSDisplayMode cannot be configured as requested : <FBSDisplayMode: ...; infxinf@0x (1080x2400/0) 60Hz sRGB SDR>` - pixel size and 60 Hz are fine, scale is 0. libMobileGestalt (MGIOMFBSupport.c, sub_19c560a54) reads `display-scale` (u32, default 0) and `display-rotation` from **IODeviceTree:/chosen**, pixel size via IOMobileFramebufferGetDisplaySize (MobileGestaltHelper sel 8/28 in the log). mkadt now adds `/chosen/display-scale` = 3 (1080x2400 @3x = 360x800 pt). ADT `shim/out/sweet-0054hi.adt` (QEMU `research/q0054-hi.adt`), image `shim/out/shim-boot-0053s.img` = 0053 kernel + 0054hi ADT. Possible catch: MobileGestalt may have cached scale 0 in `/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/...`.
- **MILESTONE: backboardd survives and opens the display (boot 0052n on v9, 15:07 UTC, `logs/boot-0052n.txt`).** No `CRASH backboardd`. It walks `IODeviceTree:/arm-io` children, matches IOMobileFramebuffer, `open AppleCLCD type 0 -> 0x0`, calls IOMFB selectors 57, 15, 22, 29, 33, 79 (GetBlock, out 1580/40), 74 (SupportedFrameInfo), 12, 6, 27, 17, 84, 50; opens IOCoreSurfaceRoot (sel 13); looks for AGXAccelerator / IOAcceleratorES / IOAcceleratorESLegacy (none, repeatedly), `IODeviceTree:/product` (none, repeatedly), `/buttons`, aop-smart-cover, IOPMrootDomain. No swaps yet. **SpringBoard now gets past display discovery** and dies (sig 5) in `-[FBSDisplayMode _initWithWidth:height:preferredScale:scaleOverride:refreshRate:gamut:hdr:rotation:virtual:validityCheck:]+580` <- `_initWithCADisplayMode:scale:rotation:` <- `FBSDisplayConfiguration _initWithImmutableDisplay:` <- `FBSDisplaySource initWithDisplay:` <- `FBSDisplayMonitor` (slide 0x14504000): "FBSDisplayMode cannot be configured as requested". Checks: width/height >= 2, preferredScale > 0, scaleOverride >= 0, refreshRate non-zero, valid gamut/HDR/rotation. Suspects: refresh rate 0 (IOMFB timing blocks answered with zeros) and/or scale 0 (MobileGestalt main-screen-scale; no /product node in the ADT). **Patch 0053**: heap text scan also on SIGTRAP and for SpringBoard (default sweetscan list backboardd,SpringBoard) to read the exact mode description.
- **Image v9 (2026-10-17) = v8 + `/private/var/containers/{Bundle,Data/System,Shared/SystemGroup,Temp}` (root:wheel 0755; on iOS these live on the data volume, absent from the rootfs) + launchd.plist with StandardOutPath/StandardErrorPath renamed to ...PatX (the in-place phone fix; daemons' stdout reaches the log via the 0048 /dev/null tee).** `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v9.img` SHA256 aa9f9139...6e67, `.simg` 12,145,303,864 bytes; written through `sudo mount -t hfsplus -o loop,force`. **Patch 0052** (`xnu/patches/0052-sweet-hfs-rename-swap.patch`, CI `39042761826` -> `xnu/out-0052`, QEMU OK, image `shim/out/shim-boot-0052n.img`): vn_rename falls back to VNOP_EXCHANGE when VNOP_RENAMEX(RENAME_SWAP) returns ENOTSUP for two regular files on one volume (HFS exchange swaps data and cnode descriptors = swap semantics). Flashing v9 started 2026-10-17 ~15:00 UTC.
- **backboardd EXCEPTION FOUND (boot 0051n, 14:41 UTC, `logs/boot-0051n.txt`, patch 0051 heap scan):** `*** Terminating app due to uncaught exception 'NSInvalidArgumentException', reason: '*** -[NSURL initFileURLWithPath:]: nil string parameter'`. First-throw stack (slide 0x337f0000): `+[NSURL fileURLWithPath:]` <- `-[BSSystemContainerForCurrentProcessPathProvider libraryPath]` <- `cachesPath` <- backboardd main+0x1d858 (StartWindowServer, shader cache path). BaseBoard: libraryPath = `BSSystemSharedResourcesDirectoryForIdentifier` = `BSSystemSharedDirectoryForIdentifier(id)` + "/Library"; that calls `container_system_path_for_identifier` (libsystem_containermanager -> `_container_legacy_lookup` -> containermanagerd XPC), which returned NULL (BaseBoard logs "Error getting shared system container ..."). With 0050 the sandbox denials are gone. containermanagerd.log.0 in the pulled (pre-0050) image: "Did not receive any persona attributes", "Expected to find at least one persona", notify_register_dispatch failed 9; `/private/var/containers` does NOT exist in the root image (on iOS it lives on the data volume). usermanagerd does create kernel personas 99/199/1000, but fails to save `/private/var/keybags/usersession.kb` and `persona.kb`: "Failed to atomically swap writing file: Operation not supported (45)" (HFS has no RENAME_SWAP). NEXT: create `/private/var/containers` (and check what containermanagerd needs for system group containers), fix or emulate RENAME_SWAP on HFS, then re-check backboardd.
- **Disk housekeeping (2026-10-17):** /home was at 4 GiB free. Moved (not deleted) `xnu/out-0010..0044` and old `shim/out/*.img`/`payload-*.bin` (everything before 0046) to `/run/media/dipa/android/ios-sweet-work/archive/{xnu,shim-out}` (6.3 GiB); /home now 8.7 GiB free. Large work files (phone-root.img 16 GiB, logs, tracev3 dumps) live in `/run/media/dipa/android/ios-sweet-work/`. **Patch 0051** (`xnu/patches/0051-sweet-crash-heap-strings.patch`, CI `39041440935`): on SIGABRT of a process in boot-arg `sweetscan` (default backboardd) the crash log prints heap text runs as `STR ...` (to find the NSException reason). Boot 0051n 14:41 UTC.
- **Boot 0049n (14:11 UTC, `logs/boot-0049n.txt`, patch 0049 trace): backboardd's IOKit lookups before it dies** (each run): `IODeviceTree:/arm-io/pearl-sep` -> none, matching ApplePearlSEPDriver -> none, `IOService:/IOResources/AppleKeyStore` open OK, matching IOHIDDevice (DeviceUsagePairs) / `HIDServiceSupport` notifications, `usb-drd,t8027` notification; **never any IOMobileFramebuffer / display lookup** - the exception happens before display detection. launchd (tracev3) shows backboardd's mach lookups denied with `error = 159: Sandbox restriction`: com.apple.mobilegestalt.xpc, com.apple.iohideventsystem, com.apple.system.notification_center, com.apple.logd, containermanagerd, ACCHWComponentAuthService, oscard. libsystem_sandbox uses `__mac_syscall("Sandbox", op, arg)` (ops: 1 init, 2 check, 3 note, 4 container path, 5/6/7/8 extensions, 0x15 check_bulk, ...); with no policy named "Sandbox" every call gets ENOPOLICY. **Patch 0050** (`xnu/patches/0050-sweet-sandbox-policy.patch`): built-in permissive MAC policy "Sandbox" in sweet_amfi.c (mpo_policy_syscall returns 0, container/extension ops ENOENT; logs first use of each op as `SWEET Sandbox: proc op N`).
- **Phone root pulled (16 GiB, 12 min, `adb exec-out dd if=/dev/block/sda34`) to `/run/media/dipa/android/ios-sweet-work/phone-root.img` (loop-mounted ro at /run/media/dipa/iOSRoot).** No .ips crash reports. logd tracev3 (Persist, LZ4 `bv41` blocks, decompressed strings in `ios-sweet-work/tracev3/all.txt`): /private/var/db/uuidtext is EMPTY so only launchd's own messages are readable. Findings: v8 launch failure = `Service could not initialize: posix_spawn(/usr/libexec/backboardd), error 0xd - Permission denied` (xpcproxy exit 78) - /dev/console not openable for the mobile user; backboardd[98] spawned `com.apple.MTLCompilerService` before SIGABRT; **launchd denies many mach lookups with `error = 159: Sandbox restriction`** (mediaserverd -> com.apple.backboard.display.services, remoted, mobiletimerd -> sleepd, identityservicesd -> apsd) and **tccd exits OS_REASON_SANDBOX "profile not found"** - no Sandbox kext/profiles on SWEET; likely cause of many daemon crash loops (next wall after the display). CF's uncaught-exception text never reaches stderr for daemons (no CF handler; libc++abi prints only the type). **Patch 0049** (`xnu/patches/0049-sweet-iokit-trace.patch`): `IOK name: ...` console lines for registry path lookups, child iterators, matching (with result count/class), matching notifications and IOServiceOpen of the processes in boot-arg `sweetiolog` (default backboardd), max 400 lines.
- **CONFIRMED: launchd StandardOut/ErrorPath=/dev/console stops backboardd from launching.** After the in-place rename (boot 0047n-b, log `logs/boot-0047n-b.txt`) backboardd launches again and dies as on v7: sig 6, `___pthread_kill <- abort <- demangling_terminate_handler <- _objc_terminate <- std::terminate <- _dispatch_client_callout <- _dispatch_once_callout <- main+0x9334` (window-server dispatch_once). It never opened AppleCLCD or IOCoreSurfaceRoot (no `SWEET FB/SURF: backboardd` lines) -> throws before/at display detection. **Patch 0048** (`xnu/patches/0048-sweet-devnull-tee.patch`, CI `39037749668` -> `xnu/out-0048`, image `shim/out/shim-boot-0048n.img`): writes to /dev/null by processes named in boot-arg `sweetnull` (default `backboardd,SpringBoard`) are printed as `|name| text`. Boot 0048n (13:48 UTC, log `logs/boot-0048n.txt`): only `|backboardd| libc++abi: terminating due to uncaught exception of type NSException` (CF's reason line goes to os_log, not stderr, despite CFLOG_FORCE_STDERR/OS_ACTIVITY_DT_MODE). Next: pull the whole 16 GiB root from recovery (`adb exec-out dd if=/dev/block/sda34`) to `/run/media/dipa/android/ios-sweet-work/phone-root.img` and read ReportCrash .ips files / logd tracev3 for the exception reason.
- **Persistent log WORKS (boot 0047n on v8, 13:31 UTC; pulled from OrangeFox: 70 KB, 111 flushes, `/run/media/dipa/android/ios-sweet-work/logs/boot-0047n.txt`).** In 3 min **backboardd was never exec'd** (v7 ran it), ~70 bare `exec xpcproxy`, SpringBoard loops on FBSDisplayMonitor (no display), mediaserverd sig 11 loop, locationd, lockdownd sig 5. Suspect the v8 plist (StandardOut/ErrorPath=/dev/console on backboardd). **In-place plist edit from recovery (no reflash):** launchd.plist is one extent at image/partition byte offset 0x1e025f000 (195 blocks; verified bytes identical on phone vs local v8 mount); renamed StandardOutPath->StandardOutPatX and StandardErrorPath->StandardErrorPatX (same length, both jobs) in blocks 68 and 105 via `adb push` + `dd of=/dev/block/sda34 seek=... conv=notrunc,fsync`, read back VERIFIED. Phone now differs from local v8 image in those 2 blocks (files in `/run/media/dipa/android/ios-sweet-work/`). Test boot 0047n 13:38:42 UTC. Recovery kernel has no hfsplus (raw block edits only).
- **Patch 0047: persistent console log (CI `39036478663` -> `xnu/out-0047`, QEMU no panic; phone image `shim/out/shim-boot-0047n.img` = 0047 + sweet-0046hi.adt + 0045n cmdline).** `_cnputs` (all console output: kernel printf + daemons' /dev/console) also appends to a 4 MiB ring in sweet_ufs.c; after the UFS partition is ready and writable (ufsrw=1) a thread writes new ring blocks + header to the LAST 1025 blocks (4 KiB) of userdata every ~1 s and SYNCHRONIZE CACHE (prints `SWEET LOG: console log to the last 4100 KiB ...`). Read: phone to fastboot -> `fastboot boot recovery/recovery.img` (OrangeFox) -> `tools/sweet-log-pull.sh OUT.txt` (adb dd of that area + `tools/sweet-log.py`). Not yet verified on the phone. Panics after the last flush are not in it (screen still shows them). 2x font attempt reverted: XNU's v_scale only scales the progress icon.
- **Boot 0046n on v8 (13:05 UTC, VID_20261017_150522_HSR_120):** phone prints `SWEET SURF: IOCoreSurfaceRoot registered` and `SWEET FB: AppleCLCD 1080x2400 stride 4320 at 0x9c000000, default surface 1` (nubs + match work on hardware). Visible userspace: early boot tasks, launchd_cache_loader, `exec SpringBoard`; no `exec backboardd` / `SWEET FB: backboardd` line seen in the readable frames (video blurry). Frame 00:47: lower half of the screen shows OLDER console text (16:01:12) below newer lines -> unconfirmed hint that a swap copied an old snapshot of the panel (CA reads the default/displayed surface = panel memory). SpringBoard still dies in `-[FBSDisplayMonitor _initWithBookendObserver:transformer:]+1160` (sig 5, slide 0x30960000). **Shim: 2x console font** (`shim/loader.c` Video.v_depth scale field = 1) so phone videos are readable; image `shim/out/shim-boot-0046b.img` = 0046n + 2x font.
- **Patch 0046: built-in IOSurface + IOMobileFramebuffer (2026-10-17, offline, NOT phone-tested).** `xnu/patches/0046-sweet-iosurface-iomfb.patch`: new `iokit/Kernel/arm/SweetSurface.{h,cpp}` (IOCoreSurfaceRoot + IOSurfaceRootUserClient: sel 13/0/4/34/35, traps 0-5, wired buffers mapped into the caller, per-client refs) and `SweetFramebuffer.cpp` (AppleCLCD : IOMobileFramebuffer on /arm-io/disp0: sizes, swap = CPU copy of enabled layers into the ABL panel memory, 60 Hz vsync via sendAsyncResult64WithOptions(CanDrop), panel memory published as the default IOSurface, kernel text console paused on the first swap only with `sweetfb_noconsole=1` (default keeps the console: pausing switches it to serial and would hide panics)); SweetPlatformExpert creates nubs for /arm-io children (not gic) attached to the platform expert (IOPlatformDevice::compareName casts its provider to IOPlatformExpert, so nubs under the arm-io nub never matched - first CI build showed that in QEMU). mkadt: /arm-io/disp0 {device_type display-subsystem, compatible sweet,display, canvas-width 1080, canvas-height 2400}. CI `39021572169` -> `xnu/out-0046`. **QEMU** (`research/q0046-hi.adt`, RAM disk init, msgbuf): `SWEET SURF: IOCoreSurfaceRoot registered`, `SWEET FB: AppleCLCD 1080x2400 stride 4320 at 0x9c000000, default surface 1`, init alive, no panic. Phone image **`shim/out/shim-boot-0046n.img`** (SHA256 9c4d2fe9..., CI `39024108588` with the review fixes: swap bounds check, zeroed 64-bit async ref, port release, 1.5 GiB wired budget, ref leak/race fixes; QEMU re-checked) = 0046 kernel + `shim/out/sweet-0046hi.adt` + the 0045n cmdline; boot it on image v8 (backboardd/SpringBoard log to console) and film. Expected new console lines: `SWEET SURF: <proc> create id ...`, `SWEET FB: backboardd sel N ...`, `SWEET FB: swap ...`. Open question for the next wall: QuartzCore's IOMFB server builds its renderer from Metal first (`CAMetalContextCreate`), GLES only when enabled; how the CPU renderer gets selected on a device without a GPU is not yet established.
- **IOSurface values ABI (offline RE, `/run/media/dipa/android/ios-sweet-work/iosurface-values.md`) - TODO in SweetSurface (0046 only accepts and drops values, so IOSurfaceCopyValue always returns NULL):** sel 9 SetValue in = {u32 id, u32 pad, IOCFSerialize([value, key]) or ([dict] = merge)}, sel 0xb RemoveValue in = {u32 id, u32 pad, key\0} (empty key = remove all); both out 4 bytes = new generation, client accepts only (gen+2)|1. Kernel after each change: gen = (gen+2)|1 (odd, never 0) -> state+0x20, serialized size (>=1) -> state+0x28. sel 0xa in {u32 id, u32 0, u8 0}, out {u32 ?, u32 gen, serialized non-bulk dict}; too small -> 0xe00002db + needed size (client retries x16). sel 0x1b in 0x88: bulk struct 0x70 @0, u64 valid size @0x70, u64 changed mask @0x78, u32 id @0x80 -> copy masked fields into state+0x30 (bit0 32B @0, bit1 16B @0x20, bit2 8B @0x30, bits3-10 1B @0x38..0x3f, bits11-14 24B @0x40/4B @0x58/8B @0x5c/1B @0x64).
- **IOMFB display matching confirmed (offline RE, `/run/media/dipa/android/ios-sweet-work/iomfb-match.md`):** the framework never matches on "AppleCLCD"; any registered IOMobileFramebuffer subclass works. `iomfb_match_callback` reads only `dfr`/`AppleTV`/`external` (CFBoolean, service itself, no parents); internal main display = all absent/false (type 0, name "primary"). Display count = /arm-io children whose device_type starts with "display-subsystem" (count 0 -> CreateDisplayList returns NULL; more nodes than services -> 30 s wait). IOMobileFramebufferOpen fails only on IOServiceOpen failure; canvas-width/height read as 4-byte CFData from the IOService-plane parent (optional). CopyProperty = IORegistryEntrySearchCFProperty on the service only. Patch 0046 (disp0 node, `external`=false, AppleCLCD : IOMobileFramebuffer) fits all of this.
- **IOMobileFramebuffer swap + notification ABI (2026-10-17, offline).** Swap record = fb+0x18, **0x46c bytes**, zeroed by SwapBegin and sent whole by `kern_SwapEnd` = IOConnectCallStructMethod(sel 5, rec, 0x46c, no output). **SwapBegin** = sel 4, no input, 1 scalar out = swap id (stored at rec+0x50). `kern_SwapSetLayer(fb, layer<4, IOSurfaceRef, CGRect a, CGRect b, flags)`: rec+0x54+4*layer = **IOSurface id**; rec+0x104 bit layer = layer enabled (rec+0x108 bit cleared); rect a (int x,y,w,h, scaled) at rec+0x64+16*layer, rect b at rec+0xc4+16*layer; rec+0x114+4*layer = transform from flags&0xf; flag bits 5/31/6/7/8/9 set bytes rec+0x2ca/0x2cc/0x2e3/0x2e5/0x2e6/0x467+layer. A NULL surface only sets the enable bit with zero id. SwapWait = sel 6 scalars [swap id, timeout, 0].
  - **Notifications**: `IOMobileFramebufferScheduleWithDispatchQueue`/`GetRunLoopSource` create an IONotificationPort and `IOConnectSetNotificationPort(conn, type, port, 0)` (kernel `registerNotificationPort`). `kern_EnableNotifications(fb, type, cb, ctx)` = **sel 72 scalars [NotifyCallbackFuncs[type], fb, type, 0]** -> the kernel keeps an async reference {port, func, refcon=fb} per type and fires it with `sendAsyncResult64`. Types: 0 HotPlug, 1 Power, 3 FrameInfo (args[0] = mask of 31-bit keys, args[1] u32, then values), 4 CRC, **5 Vsync**: 6 args, each a 32-bit half in a u64 slot: (ts lo, ts hi), (t2 lo, hi) passed through the time-ingest helper, (t3 lo, hi); the framework then calls the client's vsync callback(fb, ts, t2', t3, ctx). Vsync callbacks are dropped while the notification port has queued messages.

- **IOSurface.framework user-client ABI reversed (2026-10-17, offline, step 2 of the GUI plan).** `ipsw dyld disass research/dsc/dyld_shared_cache_arm64 --image IOSurface` (selector scan script: scratchpad `selscan.py`).
  - Connect (`_iosConnectInitalize`, pthread_once): `IOServiceGetMatchingService(IOServiceNameMatching("IOCoreSurfaceRoot"))`, retried with sleep(1) up to 241 times (a missing service stalls every client ~4 min, no crash); `IOServiceOpen(type 0)`; then **sel 13** (no inputs, struct out 0x18 bytes = `_ioSurfaceLimits`) and requires u16 at out+0x16 == 1 (ABI version); out+0 = offset/plane-base alignment mask, out+4 = bytes-per-row alignment mask (used as (x+m)&~m), +0..+0x14 also copied into IOSurface remote-method init, otherwise logs and closes the connection.
  - **Create = sel 0**: scalar in [parent id or 0], struct in = `IOCFSerialize(props, kIOCFSerializeToBinary)` (OSUnserializeBinary format; keys IOSurfaceWidth/Height/BytesPerRow/BytesPerElement/PixelFormat/AllocSize/PlaneInfo/CacheMode/IsGlobal/...), struct out **0xa68 bytes** ("lock result"). **Lookup = sel 4**: scalar in [id], same struct out. LookupFromMachPort = sel 0x22 (scalar in [port name]); CreateMachPort = sel 0x23 (scalar in [id, options], scalar out [port name]).
  - Lock result (copied to client+0x68, size 0x68 + planes*0x80, min 0xe8): 0x00 u64 base address **mapped in the caller's task**; 0x08 u64 task VA of a per-surface shared state page (+0 u64 registry id, +8/+0xa u16 bound accel ids, +0xc u32 seed, +0x14 u8 tiled, +0x20 u32 value generation, +0x24 YCbCr matrix, +0x28 u32 non-bulk values size, +0x2d u8 displayable, +0x2e u8 sysmem-only, +0x30 0x70 bytes bulk attachments); 0x10 u64 task VA of timestamp page (4 u64 indexed timestamps, +0x20 detach code); 0x18 u32 surface id; 0x1c u32 alloc size; 0x20 width; 0x24 height; 0x28 bytes per row; 0x2c buffer offset; 0x30 pixel format; 0x34 u32 (dcache flush length); 0x38 plane count; 0x40 u16 bytes/element; 0x42 u8 element width; 0x43 u8 element height; 0x44 cache mode; 0x4c u8 subsampling; 0x4d u8 prohibit-use count; 0x50 parent id; 0x54 slice count; 0x58 u64 trace id; 0x60 u64 protection options; planes[n] at 0x68+n*0x80 (+0 width, +4 height, +8 bytes/row, +0xc offset, +0x14 size, +0x18 u16 bpe, +0x1a/+0x1b u8 element w/h, +0x1c u8 component count, +0x1d address format, +0x54 u8 compression type (non-zero -> no CPU base address)).
  - **Traps** (IOConnectTrapN -> `IOUserClient::getTargetAndTrapForIndex`): 0 IncrementUseCount(id, category), 1 DecrementUseCount(id, category), 2 **Lock**(id, options, &seed_out), 3 **Unlock**(id, options, &seed_out), 4 Release(id), 5 Release after a failed create/lookup setup (id).
  - Other selectors: 5 SetYCbCrMatrix, 6 WrapClientImage, 7 WrapClientMemory, 9 SetValue (serialized), 0xa UpdateNonBulkValueCache (struct in 9), 0xb RemoveValue, 0xc BindAccel, 0x11 SetSurfaceNotify (async), 0x12 RemoveSurfaceNotify, 0x13 Log, 0x14 SetPurgeable, 0x15 SetOwnership, 0x16 SetTiled, 0x18 SetTimestamp, 0x19 GetTileFormat, 0x1a CopyDataValueBytes, 0x1b SetBulkAttachments (struct 0x88), 0x1e/0x2e-0x31 (via outlined helpers), 0x1f SetCompressedTileDataRegionMemoryUsed, 0x20 GetGraphicsCommPageAddress, 0x21 SetIndexedTimestamp, 0x24-0x26/0x2d IOSurfaceAccelerator, 0x27-0x29 shared events, 0x2a SignalEvent, 0x2b Set/InitDetachModeCode, 0x2c SetOwnershipIdentity, 0x32-0x34 data properties.
  - => SWEET kernel service: class/name **IOCoreSurfaceRoot** + IOSurfaceRootUserClient; minimum = sel 13, 0, 4, 9/0xa/0xb (values), traps 0-5, 0x22/0x23 later for cross-process surfaces (CA sends surfaces to backboardd by mach port). Memory: IOBufferMemoryDescriptor per surface, mapped into each task with createMappingInTask; ids from a global table.

- **Image v8: daemon logs on the console.** `tools/patch-launchd-plist.py IN OUT LABEL...` rewrites launchd.plist (binary, plistlib): renames every `_PanicOnCrash` to `_PanicOnCrasX` and gives the listed jobs `StandardOutPath`/`StandardErrorPath` `/dev/console` (devfs console is 0622, writable by mobile) plus `OS_ACTIVITY_DT_MODE=YES` (os_log mirrored to stderr) and `CFLOG_FORCE_STDERR=1`. v8 = v7 + that plist for com.apple.backboardd and com.apple.SpringBoard, written through the mount (796310 bytes, root:80 0644), SHA256 in `ios16-root-20H392-v8.img.sha256`, `.simg` ready; boot with `shim/out/shim-boot-0045n.img`. Goal: see backboardd's uncaught exception text and the window server's display probing. ODDITY (unresolved): the v5 raw-image rename at offset 0x1e025f000 is present in the v5-v7 image bytes, but the plist read through a Linux mount of v7 still had the original `_PanicOnCrash` keys; filefrag shows the file as one extent. Never patch file contents through raw offsets again; write through the mount.
- **IOMobileFramebuffer.framework reversed (step 1 of the GUI plan).** `ipsw dyld disass research/dsc/dyld_shared_cache_arm64 --image IOMobileFramebuffer`.
  - Display discovery (`IOMobileFramebufferCreateDisplayList` -> `getDisplayListNumber`): iterates children of `IODeviceTree:/arm-io`, counts nodes whose `device_type` is "display-subsystem" or "ext-display-subsystem" (or `compatible` "paravirtualizedgraphics,gpu"); then `iomfb_populate_display_infos` adds an IOServiceAddMatchingNotification(IOServiceFirstMatch, **IOServiceMatching("IOMobileFramebuffer")**) and runs the run loop up to 30 s until that many services matched. `iomfb_match_callback` reads service properties `dfr`, `AppleTV`, `external` (CFBoolean) and names displays (external ones "%s-%d").
  - `IOMobileFramebufferOpen(service, task, type, &fb)`: `__ioMobileFramebufferAlloc` (CFPreferences com.apple.iokit.IOMobileGraphicsFamily: canvas_width/height, override_display_width/height, override_panel_width/height, benchmark, enable_ktrace), `IOServiceOpen(service, task, type)` (GetMainDisplay passes type 0), `getEDTProperty` reads `canvas-width`/`canvas-height` from the service's IODeviceTree parent, then fills a table of `kern_*` function pointers.
  - User client selectors (`kern_*` -> IOConnectCall*): 3 _kern_GetLayerDefaultSurface[ScalarMethod_stub]; 4 _kern_SwapBegin[ScalarMethod_stub]; 5 _kern_SwapEnd[StructMethod_stub]; 6 _kern_SwapWaitWithTimeout[ScalarMethod_stub] _kern_SwapWait[ScalarMethod_stub]; 7 _kern_GetID[ScalarMethod_stub]; 8 _kern_GetDisplaySize[ScalarMethod_stub]; 10 _kern_SetTVOutMode[ScalarMethod_stub]; 11 _kern_SetWSSInfo[ScalarMethod_stub]; 12 _kern_RequestPowerChange[ScalarMethod_stub]; 13 _kern_EnableStatistics[ScalarMethod_stub]; 14 _kern_SetFlags[ScalarMethod_stub]; 15 _kern_SetDebugFlags[ScalarMethod_stub]; 16 _kern_SetTVOutSignalType[ScalarMethod_stub]; 17 _kern_SetGammaTable[StructMethod_stub]; 18 _IOMobileFramebufferIsMainDisplay[ScalarMethod_stub]; 19 _kern_SetWhiteOnBlackMode[ScalarMethod_stub]; 20 _kern_SwapSignal[ScalarMethod_stub]; 22 _kern_SetDisplayDevice[ScalarMethod_stub]; 23 _kern_SetDigitalOutMode[ScalarMethod_stub]; 24 _kern_GetHDCPDownstreamState[StructMethod_stub]; 25 _kern_GetDigitalOutState[ScalarMethod_stub]; 26 _kern_printDisplayRegs[ScalarMethod_stub]; 27 _kern_GetGammaTable[StructMethod_stub]; 28 _kern_GetDotPitch[ScalarMethod_stub]; 29 _kern_GetDisplayArea[StructMethod_stub]; 30 _kern_EnableDisableDithering[ScalarMethod_stub]; 31 _kern_SetUnderrunColor[ScalarMethod_stub]; 33 _kern_EnableDisableVideoPowerSavings[ScalarMethod_stub]; 34 _kern_SetVideoDACGain[ScalarMethod_stub]; 35 _kern_SetLine21Data[ScalarMethod_stub]; 41 _IOMobileFramebufferEnableMirroring[ScalarMethod_stub]; 42 _IOMobileFrameBufferGetMirroringCapability[StructMethod_stub]; 43 _IOMobileFramebufferSetRenderingAngle[StructMethod_stub]; 44 _IOMobileFramebufferSetMirrorContentRegion[StructMethod_stub]; 47 _kern_HDCPSendRequest[ScalarMethod_stub]; 48 _kern_HDCPGetReply[ScalarMethod_stub]; 49 _kern_SurfaceIsReplaceable[ScalarMethod_stub]; 50 _kern_SetBrightnessCorrection[ScalarMethod_stub]; 51 _kern_SetColorRemapMode[ScalarMethod_stub]; 52 _kern_SwapCancel[ScalarMethod_stub]; 53 _IOMobileFramebufferSetCanvasSize[ScalarMethod_stub]; 54 _IOMobileFramebufferGetMatrix[Method_stub]; 55 _IOMobileFramebufferSetMatrix[Method_stub]; 56 _IOMobileFramebufferKernelTests[StructMethod_stub]; 57 _kern_GetColorRemapMode[ScalarMethod_stub]; 66 _kern_SPLCSetBrightness[ScalarMethod_stub]; 67 _kern_SPLCGetBrightness[ScalarMethod_stub]; 68 _kern_SetParameter[Method_stub]; 69 _kern_SwapSetColorMatrix[StructMethod_stub]; 72 _kern_DisableNotifications[ScalarMethod_stub] _kern_EnableNotifications[ScalarMethod_stub]; 73 _kern_ChangeFrameInfo[ScalarMethod_stub]; 74 _kern_SupportedFrameInfo[Method_stub]; 75 _kern_FactoryPortal[StructMethod_stub]; 77 _kern_GetCurrentAbsoluteTime[ScalarMethod_stub]; 78 _kern_SetBlock[Method_stub]; 79 _kern_GetBlock[Method_stub]; 80 _kern_GetLinkQuality[ScalarMethod_stub]; 81 _kern_SwapCancelAll[ScalarMethod_stub]; 82 _kern_GetProtectionOptions[ScalarMethod_stub]; 83 _kern_CopyLayerDisplayedSurface[ScalarMethod_stub]; 84 _kern_SetContrast[StructMethod_stub]; 85 _kern_GetBufBlock[Method_stub]; 86 _IOMFBGainEncoderFinishEncoding[Method_stub]; UNKNOWN {}
  - => Kernel needs: an `/arm-io` child node with device_type "display-subsystem" (+ canvas-width/height) and an IOService of class **IOMobileFramebuffer** (subclass name match) attached under it, opened with type 0, implementing at least GetDisplaySize(8), IsMainDisplay(18), GetID(7), GetLayerDefaultSurface(3), SwapBegin(4)/SwapEnd(5 struct)/SwapWait(6), Enable/DisableNotifications(72), frame info(73/74), CopyLayerDisplayedSurface(83), plus IOSurface for the swapped buffers. NEXT: CoreAnimation's AppleDisplay/IOMFBDisplay usage of these (constructor, first swap, vsync), then IOSurface.framework's IOSurfaceRoot selectors.
- **GUI PLAN (decided 2026-10-16): CPU rendering + kernel IOMobileFramebuffer.** User: CPU rendering is fine for now (goal = prove the GUI runs), may later research an Apple-style GPU driver for the Adreno 618 -> keep display output and renderer separable. QuartzCore findings (symbols from the cache's .symbols subcache: `ipsw dyld symaddr research/dsc/dyld_shared_cache_arm64 --image QuartzCore`; strings: `ipsw dyld macho ... QuartzCore --strings`):
  - Renderers: `sw_new_context` (CA::OGL::SWContext, full CPU renderer incl. blur, images, IOSurface-backed surfaces, make_buffer_current(WindowServer::Surface)), `gles_new_context`, `metal_new_context`, `new_null_context`. Env knobs include CA_ENABLE_OGL, CA_DISPLAY_TYPE, CA_FORCE_LOCAL_SERVER, CA_FORCE_TIMER, CA_CANVAS_WIDTH/HEIGHT, CA_MAIN_DISPLAY_SCALE/ORIENTATION, CA_DISABLE_RENDER, CA_ALWAYS_RENDER (selection logic not traced yet).
  - `-[CAWindowServer _detectDisplays]` (0x1884e3150) iterates static tables `open_funcs`/`count_funcs` = AppleCLCDDisplay, AppleRGBOutDisplay, AppleWirelessDisplay only; each `count()` = `display_count_of_type(IOMFBDisplayType)` over **`IOMobileFramebufferCreateDisplayList()`**, `open(i)` = `create_display_of_type` -> `CA::WindowServer::AppleDisplay(CFString name, ..., IOMFBDisplayType)` (an IOMFBDisplay driven by IOMFBServer: vsync_callback, frame_info_callback, swaps). `CA::WindowServer::VirtualDisplay` exists but is never auto-detected (explicit API only). => the main display MUST come from an IOMobileFramebuffer kernel service.
  - NEXT: reverse IOMobileFramebuffer.framework: IOMobileFramebufferCreateDisplayList / IOMobileFramebufferOpen (service matching, display type property), the user-client selectors used by IOMFBServer (display size/modes, swap begin/set-layer/end with IOSurface ids, vsync notifications), then the IOSurface kernel side (IOSurfaceRoot user client: create/lookup/lock, memory mapping) that both IOMFB swaps and CA surfaces need. Kernel: SWEET IOMobileFramebuffer service that copies the swapped IOSurface to the 1080x2400 framebuffer at 0x9c000000.
- **logd fixed; backboardd = DISPLAY WALL (boot 0045n on v7, 21:08:57 UTC, frames VID_20261016_230850 00:55-01:28, slide 0x4c3ec000, `research/crash-0045n-v7.txt`).** No `CRASH logd` any more; new daemons run (runningboardd, WirelessRadioManagerd, networkserviceproxy, dasd, cloudpaird, magicswitchd, atc, askpermissiond, ManagedSettingsAgent, containermanagerd uses AKS 0/17). New: locationd sig 11 at CFRunLoopAddSource+132 (NULL source) from its main+0x2af138 in a dispatch_once. **backboardd** sig 6: abort <- std::terminate <- _objc_terminate <- dispatch_once <- main+0x9334 = the "start %{public}@..." wrapper (0x100009264) for **"window server"** (block 0x10000a770 -> dispatch_once body 0x10001d7f0 = StartWindowServer): MTLSetShaderCachePath, `[CAWindowServer serverWithOptions:@{kCAWindowServerDisableUpdatesOnMainDisplay: @YES}]`, `setRendererFlags:`, **`mainDisplay`** -> `displayId` -> `[CADisplay displayWithDisplayId:]`, setWindowServerDisplay:, bounds, pointScale, currentMode, preferredScale, nativeOrientation, touchScales... With no display, mainDisplay is nil and it throws. (HID system and GS start fine before it.) SpringBoard dies on the same missing display (FBSDisplayMonitor). QuartzCore display backends (from the cache's .symbols subcache, `ipsw dyld str`): `CA::WindowServer::AppleCLCDDisplay` (IOMobileFramebuffer hardware) and **`CA::WindowServer::VirtualDisplay`** (open(), new_server, clone_update). `CA_DISPLAY_TYPE` and `CA_FORCE_LOCAL_SERVER` strings exist in QuartzCore but have no direct xref (likely read via a table of CA_* env names). NEXT: find how CA::WindowServer::Server enumerates displays (IOMobileFramebuffer services vs VirtualDisplay / CA_DISPLAY_TYPE) and choose: (a) kernel IOMobileFramebuffer service + IOSurface, or (b) a VirtualDisplay rendered by CA's CPU path (CA::OGL::SW) and copied to the framebuffer.
- **watchdogd + CommCenter + identityservicesd fixed (boot 0045n on v6, 20:41:30 UTC, frames VID_20261016_224133 00:39-01:13, slide 0x20fec000).** `SWEET WDT: watchdogd sel 0 in 0/0 out 1/0 -> ok`, no watchdogd/CommCenter/identityservicesd crashes (CommCenter/identityservicesd now call AKS 0/17/7). usermanagerd boot task runs (UMD_INIT creates primary session uid 501 "mobile", personas 99 System and 199 Default registered with the kernel); `Failed to atomically swap writing file /private/var//keybags/usersession.kb: Operation not supported (45)` (HFS lacks the atomic swap rename; non-fatal so far). Remaining: SpringBoard (FBSDisplayMonitor, no display), backboardd (uncaught exception), mediaserverd, lockdownd (crash inside obfuscated code, main+0x4c1b4?), logd. **logd**: main+0x18160 = `BUG IN LIBTRACE: Failed to migrate directory` from 0x10001801c(dir 0): 0x100016538 requires the dir to exist with uid/gid/mode from the table at 0x10002df14 (0: /private/var/db/diagnostics 272:272 0751, 1: /private/var/db/uuidtext 272:272 0755, 2: /private/var/db/diagnostics/timesync 272:272 0755) plus a `.migrated` file, else XPC "operation 6" to a helper and crash. **Image v7** = v6 + those dirs/markers (also in mkiosroot.sh), SHA256 in `ios16-root-20H392-v7.img.sha256`, `.simg` ready. Boot with `shim/out/shim-boot-0045n.img`.
- **Exit-reason text works (boot 0044n, frames VID_20261016_221726 00:32-00:53, slide 0x22d5c000).** CommCenter/identityservicesd: `couldn't dlopen libobjc-trampolines.dylib: dlopen(/usr/lib/libobjc-trampolines.dylib, 0x0106): tried: '/usr/lib/libobjc-trampolines.dylib' (no such file, not in dyld cache)`: the file only exists in the OS cryptex and dyld does not search cryptexes at ignition_level=1. 19 cryptex files have no root counterpart (OS: DriverKit dyld cache + .symbols, VisualTestKit, libffi-trampolines, libobjc-trampolines, libstdc++ 6.0.9 + 2 symlinks; App: SafariSupport.bundle, AuthenticationServicesAgent, com.apple.Safari.History, passwordbreachd, safarifetcherd, webbookmarksd, webinspectord, webpushd) -> hard-linked (symlinks copied: Linux hfsplus cannot hard-link symlinks); `tools/mkiosroot.sh` does it generically. watchdogd still crashed: the `-wdt_no_pmu` / `/arm-io/wdt no-pmu` check (0x10000a01c) only runs when os_variant_has_internal_diagnostics; otherwise 0x100009b18 looks up IOServiceMatching("IOService") + IOPropertyMatch {IOPMUPrimary: 1} (NSConstantDictionary) and crashes if absent, then IORegistryEntrySetCFProperty(boot stage 0xff) (failure only logged). Patch **0045**: IOWatchdog sets IOPMUPrimary = 1 and accepts setProperties; CI `38961814194` -> `xnu/out-0045`. **Image v6** = v5 + the 19 cryptex links, SHA256 7c610c6a...297a, `ios16-root-20H392-v6.simg` (full flash needed). Boot image `shim/out/shim-boot-0045n.img` (0045 + sweet-0044hi.adt). Still open: SpringBoard (no display), backboardd (uncaught exception, reason none), mediaserverd (Fig NULL dict), logd (main+0x18160), lockdownd (main+0x4c1b4).
- **System survives daemon crashes (boot 0043p, video frames VID_20261016_215006 00:25/00:42/00:54).** With the v5 plist patch no panic: launchd keeps launching (runningboardd, powerd, tccd, healthd, peopled, cryptexd, routined, aksd, mediaremoted, familynotificationd, nanoprefsyncd, navd, cloudpaird, passd, amsaccountsd, accessoryupdaterd, wcd ...). Shared cache slide that boot 0x406b4000 (`research/crash-0043p.txt`). watchdogd still crashed at main+0xb82c from the PMU step: `-wdt_no_pmu` is only honored when os_variant_has_internal_diagnostics; customer builds read `no-pmu` from IODeviceTree:/arm-io/wdt (IORegistryEntrySearchCFProperty) -> mkadt adds /arm-io/wdt {no-pmu}. **cryptexd** sig 6: abort_with_payload <- os_crash_fmt <- `__darwin_arm_secure_boot_chip.cold.7` ("panic: failed to get crypto algorithm") <- `_img4_chip_select_personalized_ap`: reads /chosen use-ddi-secure-boot, allow-ecid-mismatch, crypto-hash-method ("sha1" | "sha2-384"), /chosen/asmb lp-smb0/1 -> mkadt adds crypto-hash-method "sha2-384". **identityservicesd** sig 6 = same `_objc_fatal` in imp_implementationWithBlock as CommCenter (block trampolines; message needed). lockdownd sig 5 at main+0x4c1b4. Patch **0044**: crash report adds `CRASH name reason ns N code X: text` (exit reason description = abort_with_payload text). CI `38959096811` -> `xnu/out-0044`, QEMU OK. Image `shim/out/shim-boot-0044n.img` = 0044 + `shim/out/sweet-0044hi.adt` (wdt no-pmu, crypto-hash-method) + cmdline (wdt=-1, no -wdt_no_pmu).
- **First symbolicated daemon crashes (boot 0043u on journaled v4, 19:38:53 UTC; video frame chat image 36; transcribed in `research/crash-0043u.txt`; shared cache slide 0x40d60000 for every process).** (Gemini's video transcription invented values, use frames only.) `tools/sweet-crash.py research/dsc/dyld_shared_cache_arm64 x research/crash-0043u.txt`:
  - **watchdogd** pc main+0xb82c (`_os_crash` trap helper) from 0x100009bb0 = set PMU boot stage via IORegistry (no PMU) -> fix: boot-args `wdt=-1 -wdt_no_pmu` (Apple's own test mode writes "%s wdt=-1 -wdt_no_pmu"; watchdogd logs "skipping setting PMU boot stage because -wdt_no_pmu found in boot-args or no-pmu found in EDT"). Kernel effect of wdt=-1: sched hygiene debug off, zone_exhausted_timeout -1 (harmless).
  - **SpringBoard** sig 5 in `-[FBSDisplayMonitor _initWithBookendObserver:transformer:]+1160` <- `+[FBDisplayManager sharedInstance]` <- `FBSystemShellInitialize` <- `SBSystemAppMain`: no main display. GUI WALL: display service (IOMobileFramebuffer / CoreAnimation display).
  - **backboardd** sig 6: abort <- std::terminate <- _objc_terminate (uncaught exception; message not shown).
  - **CommCenter** sig 6: `_objc_fatal` in `imp_implementationWithBlock` (from `+[_PFRoutines initialize]`, CoreData): objc block trampolines cannot be allocated -> likely kernel gap (trampoline page remap); will hit many processes.
  - **mediaserverd** sig 11: CFDictionaryGetValue(NULL) in FigNotificationListenerStartNotifications (routing session manager).
  - **logd** sig 5 at its main+0x18160 (bt main+0x9dfc); lockdownd sig 5 (not yet symbolicated).
  - Image v5 = v4 + launchd.plist (`/System/Library/xpc/launchd.plist`, contiguous at image offset 0x1e025f000, 1456980 bytes) with the 7 `_PanicOnCrash` keys renamed `_PanicOnCrasX` in place (raw image patch, no metadata change) -> `diff-v4-v5.simg` = 7 blocks; v5 SHA256 78f96974...185a. Boot image `shim/out/shim-boot-0043p.img` = 0043 + `wdt=-1 -wdt_no_pmu`.
- **0043 console crash reports (QEMU verified); image `shim/out/shim-boot-0043u.img`; NEXT: flash v4 + boot 0043u.** Boot 0042u (video photo IMG_20261016_211646): short exec lines work; watchdogd crashes with NO `SWEET WDT:` line (fails before its first IOWatchdog call: lookup or IOServiceOpen, or elsewhere); lockdownd, SpringBoard, mediaserverd, CommCenter, identityservicesd, backboardd, watchdogd all crash repeatedly ("Too many corpses being created" = corpse limit, no crash reports). AKS callers: lockdownd (0, 7), imagent/sleepd (0, 17, 7), backboardd (0, 17), UserEventAgent (0, 7, 102, 103 -> unsupported). Patch **0043**: `sweet_crash_log` (osfmk/kern/exception.c, called from proc_prepareexit for crash exits on the current proc) prints `CRASH name[pid] sig S code (exc<<32|code) sub X slide SR mh MH`, `CRASH name pc lr sp fp far`, `CRASH name bt` (10 fp frames); AKS sel 103 notify_state_is_set -> 0. CI `38954520419` -> `xnu/out-0043`. QEMU test: init forks, child `brk #1`: `CRASH launchd[2] sig 5 code 0x600000001 sub 0x1000004f0 slide 0x0`, pc correct, parent keeps running (pid 1 crashes panic before proc_prepareexit, so test with a child). `tools/sweet-crash.py CACHE ROOT [report]` symbolicates typed-in CRASH lines (`ipsw dyld a2s` with addr - slide; main binary offsets = addr - mh + 0x100000000).
- **v3 reflashed 18:50-18:55 UTC (`research/flash-userdata-v3b.log`, 24/24 OKAY); 0042u booted 19:01:17 UTC on the clean disk (`research/boot0042u-2.log`), SLOW MO VID pending (watchdogd failure reason).** ABL hangs on the first `fastboot boot` after every big flash; user re-enters fastboot. User gave standing approval to reflash/boot without asking (memory standing-flash-approval). Commits now end with `Co-Authored-By: dipa-studio <183933817+dipa-studio@users.noreply.github.com>` (user request; never a Claude trailer).
  - watchdogd flow: connect_to_kext (0x100005408): IOServiceGetMatchingService("IOWatchdog") fails -> "failed to discover" + _os_crash; IOServiceOpen(type 1) fails -> "IOServiceOpen failed with error : 0x%x" + _os_crash. Then sel 0 (out 1 scalar): 0 -> "userspace monitoring disabled", 0x100009bb0, sleep 2, exit(0); nonzero -> "userspace monitoring enabled", normal operation.
  - **Image v4 (JOURNALED):** `tools/mkiosroot.sh` now does `mkfs.hfsplus -J`, mounts with `-o loop,force`, adds the /System/Library/Caches/com.apple.dyld hard links (44) and /private/var/keybags/systembag.kb (0700/0600 root). Built from the IPSW dmgs (OS 087-86698-044, SystemOS 087-86593-047, AppOS 087-86715-047) -> `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v4.img` SHA256 fba4aeae...ec0f9 + `.simg`. Header: attr 0x80002100 (unmounted, journaled), journal info block 129, journal 8 MiB at 532480 flagged need-init. Linux `fsck.hfsplus -n` reports "Volume header needs minor repair" on any fresh journaled volume even after -y (quirk). QEMU: 64 MB journaled test root (`rd=md0 rootrw=1`, 0042 kernel): `hfs: Initializing the journal (joffset 0x3000 sz 0x80000)` -> mounted -> init runs, no panic. NEXT: flash v4 (full), boot 0042u.
- **SPRINGBOARD STARTS (boot 0041u 18:39:53 UTC, photo IMG_20261016_204142).** backboardd, bluetoothd, fairplayd.H2, SpringBoard (pid 111, crashed: "Too many corpses"), xpcproxy run; `SWEET AKS: backboardd sel 0 -> 0`, `sel 17 in 1/0 out 0/4096 -> 0`. Panic: watchdogd[113] exited, namespace 2 subcode 5 (SIGTRAP = its _os_crash): watchdogd crashes on purpose when IOServiceGetMatchingService("IOWatchdog") fails ("connect_to_kext() unexpectedly failed") or IOServiceOpen(type 1) fails ("IOServiceOpen failed with error"); IOWatchdog DOES register (QEMU msgbuf: `SWEET WDT: IOWatchdog registered`), cause not on screen yet -> need video. Note `wdt_test=no_user_checkin` makes watchdogd log "detected testing boot-args to not run, exiting" (path not reached here?). **HFS CORRUPTION:** `hfs_swap_BTNode: offset #0 invalid (0xBC1D) (blockSize 0x2000 numRecords 81)`, `node=19677 fileID=4` (catalog), `hfs_mark_inconsistent` repeated. Likely cause: non-journaled HFS + unclean panics while writing (0038e wrote a 2.7 GB core then panicked; every boot since ends in panic). Plan: reflash v3 (clean), longer term HFS journaling. Patch **0042**: one short `exec NAME` console line instead of the 3-line "Allowing spawn of iOS binary" notice; CI `38949451276` -> `xnu/out-0042`; image `shim/out/shim-boot-0042u.img` (same cmdline as 0041u).
- **LAUNCHD DAEMONS RUN (boot 0039u, 18:29:13 UTC, photo IMG_20261016_203052).** With `launchd_unsecure_cache=1` all boot tasks pass and launchd starts LaunchDaemons (pids > 100: identityservicesd 114 and lockdownd 106 crash, "Too many corpses being created"). Fatal: `watchdogd: ERROR: failed to discover watchdog KEXT service` -> exit (namespace 2 = signal, subcode 5) -> `_PanicOnCrash` panic. watchdogd: IOServiceMatching("IOWatchdog"), IOServiceOpen type 1, IOConnectCallScalarMethod sel 0/1 (check in)/3/4 (disable/enable userspace monitoring)/5, IOConnectCallStructMethod sel 2 (1 KiB in) and 9 (small out); VM path ("detected virtual machine environment and no watchdog KEXT found, exiting...") only when it detects a VM. Console also flooded with `hfs: set hardlink bit on vol=iOSRoot cnid=321318` (Linux-made hard links lack kHFSHasLinkChainBit; repaired only in memory on each lookup). Patches **0040** (`iokit/Kernel/arm/SweetWatchdog.cpp`: IOWatchdog + IOWatchdogUserClient, all selectors succeed with zeroed outputs, each logged once as `SWEET WDT: ...`) and **0041** (sweet_hfs hfs_catalog.c: the three link-repair printfs limited to 8 per boot); CI `38948245372` PASSED -> `xnu/out-0041` (QEMU regression OK). Image `shim/out/shim-boot-0041u.img` (0041 + sweet-0038hi.adt + ufsrw rootrw + launchd_unsecure_cache=1) booted 18:39:53 UTC (`research/boot0041u.log`), photo pending.
- **v3 FLASHED + keybag passes; next wall AMFI (launchd_cache_loader).** User said "flash, nothing to lose": `fastboot -S 512M flash userdata ios16-root-20H392-v3.simg` 17:51:52-17:57:01 UTC, 24/24 chunks OKAY (`research/flash-userdata-v3.log`). userdata = v3 (SHA256 fa84274c...22df) until the next rw boot. ABL fastboot then hung ("Sending" forever, `reboot bootloader` timed out) until the user re-entered fastboot by hand (common Xiaomi ABL crash). Boot 0038e 18:06:15 UTC (`research/boot0038e-3.log`), photos IMG_20261016_200812/200838: keybag OK, then boot tasks tzinit (`Bad zoneinfo link`, resets to system partition, OK), finish-restore, finish-demo-restore, sysstatuscheck, prng_seedctl (`failed to load kernel prng seed`, `failed to load virtual random (-147)`, AllowCrash), auearlyboot, then **launchd_cache_loader: `abort: Unable to find AMFI`** -> 2.7 GB core written to /cores in 91 s -> launchd panic `launchd_cache_loader[22] exited -- exit reason namespace 7 subcode 0x1`. launchd_cache_loader: SecStaticCodeCheckValidity of /System/Library/xpc/launchd.plist with detached .sig, then IOServiceMatching("AppleMobileFileIntegrity") + IOServiceOpen type 0 + IOConnectCallMethod sel 6 (1 scalar = 1, struct in = cdhash) = trust the cdhash, then sends the cache to launchd. Boot-arg `launchd_unsecure_cache=1` skips signature + AMFI ("Using unsecure cache"); the value is parsed with strtoul base 10 (helper 0x100002da8), so a path = 0 = off: boot 0039w (18:17:13 UTC, `=/System/Library/xpc/launchd.plist`, photo IMG_20261016_202008) still aborted `Unable to find AMFI` (core dump now skipped: `Failed to generate core file ... error 14`, so 0039 works). Image `shim/out/shim-boot-0039u.img` uses `launchd_unsecure_cache=1`. Patch **0039**: do_coredump = 0 on SWEET (kern.coredump sysctl still works); CI `38945267341` -> `xnu/out-0039` (_do_coredump now in __common). Image `shim/out/shim-boot-0039w.img` = 0039 + sweet-0038hi.adt + ufsrw rootrw + `launchd_unsecure_cache=/System/Library/xpc/launchd.plist`. TODO later: real AppleMobileFileIntegrity IOService (sel 6 trust cdhash etc.).
- **Image v3 ready, awaiting user "flash".** Boot 0038w 17:38:10 UTC, photo (chat image 30): `SWEET AKS: keybagd sel 0 -> 0x0`, `sel 14 out 1/0 -> 0x0` (x2), `MKB_INIT: mount is with NO CPROTECT ... does not support Data Protection`, `System Keybag loaded`; then keybagd still opens /private/var/keybags/systembag.kb (0x100012d3c, for BackupKeyBagKeys) -> ENOENT, `no-effaceable-storage` not set -> `Can't load the keybag. tears in rain... Time to die` -> `FATAL KEYBAG ERROR: kb_load` -> reboot -> Halt/Restart Timed Out panic. Fix: ADT `/defaults/no-effaceable-storage` (mkadt.py; `shim/out/sweet-0038hi.adt`, `research/q0038-hi.adt`, QEMU OK) + file `/private/var/keybags/systembag.kb` (0600 root, dir 0700; XML plist {KeyBagKeys: data}). **v3 image** `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392-v3.img` = v2 + that file, fsck OK, SHA256 fa84274c...22df; `ios16-root-20H392-v3.simg` (img2simg: zero blocks become FILL chunks, so a full flash overwrites every block the rw boots changed). Flash: `fastboot -S 512M flash userdata ios16-root-20H392-v3.simg`, then boot `shim/out/shim-boot-0038e.img` (0038 + sweet-0038hi.adt + ufsrw=1 rootrw=1).
- **0038 AppleKeyStore (CI 38938744130 PASSED -> `xnu/out-0038`; QEMU msgbuf: `SWEET AKS: AppleKeyStore registered (no passcode, unlocked)`; phone image `shim/out/shim-boot-0038w.img` booted 17:38:10 UTC, `research/boot0038w.log`, photo pending).** QEMU full kernel log trick (fb.txt is only the last screen): `llvm-nm KERNEL | grep _msgbufp` -> `--hmp "x /1gx ADDR"` gives struct msgbuf address (static, 0xfffffe0007b56678 on 0038) -> `--hmp "x /3gx STRUCT"` gives bufc (3rd quad) -> `--hmp "memsave BUFC 0x20000 \"FILE\""` (quote the file name), `tr -d "\0" < FILE`. Same inputs give the same addresses. Boot 0037w 17:08:35 UTC, photo IMG_20261016_191052: bindfs fixed mount; mount-phase-1/2 pass; `cc_fips_test` boot task: all corecrypto FIPS POST tests PASSED in userspace; then keybag boot task `keybagd --init`: `MKB_INIT: FATAL KEYBAG ERROR: failed to load system bag`, `Could not get options entry from the device tree` (x2, IODeviceTree:/options = NVRAM, non-fatal), `REBOOTING INTO RECOVERY MODE` -> reboot -> panic `Halt/Restart Timed Out @IOPlatformExpert.cpp:884` (no restart path on SWEET).
  - keybagd (static libaks): load_devicebag (0x100012c30) calls aks_get_system (sel 14, 0-1 scalar in, 1 out) and loads /private/var/keybags/systembag.kb only if the result is 0xe00002f0 (NotFound); any other error -> fatal; SUCCESS -> skip the file (userspace-reboot path). systembag.kb is a plist {KeyBagKeys}; decrypted with effaceable storage unless IODeviceTree:/defaults has `no-effaceable-storage`. Image has no /private/var/keybags. has_data_protection: statfs of /private/var; no cprotect on our HFS -> device-bag volume mapping skipped.
  - libaks connection: IORegistryEntryFromPath / IOServiceMatching("AppleKeyStore"), IOServiceOpen type 0, then selector 0 (no args) must succeed.
  - **AppleKeyStore selector map (iOS 16.7 AppleKeyStore.framework, via `ipsw dyld disass`):** 0 open, 2 create_bag, 3 save_bag, 4 unload_bag, 5 set_system_with_passcode, 6 load_bag, 7 get_lock_state (1 in, 1 out; bit 2 = unlocked since boot), 9 unlock_device, 10 wrap_key, 11 unwrap_key, 12 unlock_bag/test_stashed_kek, 13 lock_bag, 14 get_system, 15 change_secret_se, 16 internal_state, 17 get_device_state (1 in, struct out <=4K: DER SET of SEQUENCE{UTF8 key, INTEGER}: ss state, sls lock_state (MKBGetDeviceLockState returns it), sb backoff, sbo, sfa failed attempts, sfao, sgs generation, sas assertions, sgpe grace, srcd countdown, sr reserved), 18 recover_with_escrow_bag, 19 obliterate_class_d, 20 drain_backup_keys, 21/22 set/clear_backup_bag, 23 get_bag_uuid, 24 rewrap_key_for_backup, 26/27 assert_hold/drop, 30/31 set/get_configuration, 33-37 stash, 38 auth_token_create, 40 generation, 41 fdr_hmac_data, 42 verify_password, 43 _aks_operation, 44 remote_session, 49/50 signing keys, 51/53/54 stash enable/persist/escrow, 55 unload_session_bags, 57/58 remote peer, 59-62 smartcard, 63 migrate_s_key, 65 set_keybag_for_volume_with_cookie_persona, 66/67 sync bags, 68 copy_volume_cookie_persona, 69-73 se_*, 74-79/84/85/99 fv_* (FileVault/VEK), 80/81 absinthe, 82 make_public_backup_bag, 83 drop_auxiliary_auth, 86 kext get/set options, 87 invalidate_bag, 88-91/94/95/106/107 se_*, 92 lower_iteration_count, 93 get_internal_info, 96-98/117 keybag_persona create/list/delete, 100/101 assert promote/consume, 102/103 notify_state set/is_set, 104 fairplay, 105 change_secret_epilogue, 108 delete_xart_leak, 110-113 backup volume, 114 sealed_hashes_set, 115 prewarm_sps, 118-128 AKSIdentity*/AKSGetLastUser.
  - Patch **0038**: `iokit/Kernel/arm/SweetKeyStore.cpp` (class AppleKeyStore on IOResources, IOUserClientClass AppleKeyStoreUserClient; personality in KernelConfigTables.cpp): 0/4/5/9/12/13/26/27/55/102 success, 14 -> handle 0, 7 -> 0x4, 17 -> DER state (ss 4, sls 0), others kIOReturnUnsupported; logs `SWEET AKS: <proc> sel N arg0 in a/b out c/d -> ret` for every call.
  - Tools: shared cache copied to `research/dsc/` (git-ignored; ipsw needs a writable dir for its .a2s symbol cache); `ipsw dyld disass research/dsc/dyld_shared_cache_arm64 --image AppleKeyStore|MobileKeyBag`; scratchpad `annot2.py BIN DIS FIXUPS` annotates llvm-objdump output with strings and import names (`ipsw macho info --fixups`).
- **0037 bindfs (phone boot 0037w pending photo).** Boot 0036mw 16:57:47 UTC, photo IMG_20261016_190102: WRITABLE ROOT WORKS: `/dev/ufsroot0 on / (hfs, local, noatime)` after mount_hfs update (GetMasterBlock EBUSY harmless), coredump of mount written to /cores (rw). Then `mount: failed to mount /private/preboot/5CBE3601.../usr/standalone/firmware -> ...: Operation not supported by device (19)` -> exit 74 -> launchd panic `mount[2] exited`. Cause: the macOS-derived config had nullfs but no bindfs (ENODEV = unknown fs type). Caller passes env 0 -> bind not required, ENOENT (missing source dir) tolerated. Patch **0037** adds `bindfs` to FILESYS_BASE in MASTER.arm64.sweet; CI `38936550483` -> `xnu/out-0037` (bindfs_vfsops present; QEMU probe regression OK). Image `shim/out/shim-boot-0037w.img` (0037 + sweet-0036hi.adt + ufsrw=1 rootrw=1) booted 17:08:35 UTC (`research/boot0037w.log`). NOTE: userdata has now been modified by rw boots; it no longer equals the v2 image, so sparsediff with v2 as OLD is not safe any more (full reflash or a new baseline needed).
- **0036 phone: launchd boot tasks run; mount -P 1 needs /chosen/boot-manifest-hash.** Boot 0036hr 16:15:32 UTC, photo IMG_20261016_185236: platform check passes; fsck boot task runs (`fsck: not booting main or diagnostic OS. Skipping fsck on OS container`); mount-phase-1: `failed to get filesystem info` x2 (no IODeviceTree:/filesystems/fstab, non-fatal), `mount: data volume missing, but not required in env: 0`, mount_hfs update of /: `GetMasterBlock: Error 16 opening /dev/ufsroot0` (EBUSY, mounted block dev, non-fatal) then mount() EROFS (read-only boot) -> `mount: / failed with 1`; then `failed to get boot-manifest-hash` -> errx exit 66 -> launchd panic `mount[3] exited`. /sbin/mount: fn 0x100005f90 reads IODeviceTree:/chosen boot-manifest-hash (hex), bindfs-mounts /private/preboot/<HEX>/usr/standalone/firmware (ENOENT tolerated unless required). `tools/mkadt.py` now adds `boot-manifest-hash` = SHA-384("sweet boot manifest") (5CBE3601...5205). ADTs `shim/out/sweet-0036hi.adt`, `research/q0036-hi.adt` (QEMU probe OK, csops 0x26000001). Image `shim/out/shim-boot-0036mw.img` (0036 + new ADT + ufsrw=1 rootrw=1), booted 16:57:47 UTC (`research/boot0036mw.log`): FIRST WRITABLE BOOT of userdata (restore source: v2 image on SSD).
- **0036 CS_SIGNED (phone boot 0036hr pending photo).** Phone boot 0035hr 2026-10-16 15:57:02 UTC (`research/boot0035hr.log`, photo IMG_20261016_180249): highmem works on hardware; shared cache maps (trust-cache warnings only), Apple launchd runs (`Darwin Bootstrapper Version 7.0.0`, `entering ondemand mode`), starts boot task fsck, then userspace panic `boot task is not a platform binary (fsck, /sbin/fsck)`. launchd+0x3fea0: `csops(pid, CS_OPS_STATUS)` must have bit 0x04000000. Cause: nothing set CS_SIGNED (AMFI does it in vnode_check_signature), so csproc_get_blob() returns NULL for every process and csops never reports CS_PLATFORM_BINARY (also breaks per-process cdhash/entitlement queries). QEMU probe init (`csops` status printer, scratchpad csq/) on 0035: `0x02000001`; patch **0036** (`*cs_flags |= CS_SIGNED` in the SWEET AMFI hook), CI `38929635791` -> `xnu/out-0036`: `0x26000001`. Images `shim/out/shim-boot-0036hr.img` / `-0036hw.img` (same cmdlines as 0035). 0036hr booted 16:15:32 UTC (`research/boot0036hr.log`). Next launchd boot tasks (embedded __config plist): fsck -qL and mount -P 1/2 (RequireSuccess); no /etc/fstab on the image.
- **0035 ENTITLEMENTS + PLATFORM BINARIES (QEMU verified).** `xnu/patches/0035-sweet-amfi-entitlements-platform-binaries.patch`: new `iokit/Kernel/arm/SweetEntitlements.cpp` (OSObject subclass: OSDictionary from OSUnserializeXML of the signature's XML entitlements + original XML for CS_OPS_ENTITLEMENTS_BLOB); `bsd/kern/sweet_amfi.c` answers queryEntitlementBoolean/String(+WithProc, string also matches array members), copyEntitlementAsOSObject(+WithProc, retained), asdict (retained), get_xml (kalloc_data copy); built-in MAC policy "SWEET AMFI" (registered from bsd_init before vfs/exec) with mpo_vnode_check_signature: every signed binary on the MNT_ROOTFS mount gets CS_PLATFORM_BINARY (stand-in for AMFI's static trust cache: iOS system binaries are ad-hoc, cd_flags 0x2, platform byte 0), and attaches entitlements ONLY for the writable copy (cs_blob != csb_ro_addr; revalidation passes the RO blob). LESSON: first version attached in adjustContextWithoutMonitor -> QEMU `unable to adjust OSEntitlements context without monitor: 53` because ubc_cs_convert_to_multilevel_hash (4K-page signatures on 16K kernel) sets csb_entitlements_blob = NULL; ALL iOS 16 binaries (launchd, backboardd, SpringBoard) use 4K code pages, so this would have broken launchd on the phone. Boot-arg `sweet_amfi_debug=1` logs `SWEET AMFI: <ident>: N entitlements (test: ...)`. `tools/mkinit.py OBJ OUT [ENTS.plist]` adds an XML entitlements blob (special slot -5; default output byte-identical). QEMU `research/q0035-ent` (RAM disk `research/root-hfs-ent.img`, init with 3 test entitlements, highmem): `org.sweet.init: 3 entitlements (test: bool 1 string 1 array 1)` then init PID 1. MAC policies loaded: 0034 = 1, 0035 = 2 (QMP `mac_policy_list`). CI `38909807230` -> `xnu/out-0035`. Phone images: `shim/out/shim-boot-0035hr.img` (highmem, ro), `-0035hw.img` (highmem, +ufsrw=1 rootrw=1), `-0035r.img` (low mem fallback).
- **PHONE TEST ORDER (updated):** 0035hr -> if instant reset, 0035r -> then 0035hw.

- **HIGHMEM: XNU in the upper DDR bank, ~3.95 GiB (was 1.2 GiB).** Live FDT memory = <0x80000000 2G> + <0x1_00000000 0xfcc00000>; all fixed reserved-memory carve-outs are in the low bank (highest: ramdump_fb 0xaf000000, rmtfs ~0xfde01000), dynamic pools have alloc-ranges <= 0xffffffff, UFS node has no `iommus` (Linux DMAs anywhere). `tools/mkadt.py --highmem` sets /chosen dram-base 0x100000000 dram-size 0xfcc00000; `tools/mkpayload.py` now takes phys_base/mem_size from the ADT (default payloads byte-identical, verified); `tools/qemu-sweet.py` sizes -m from the payload (8G for highmem). Patch **0034** (`0034-sweet-ufs-dma-above-4g.patch`): UFS refuses DMA memory above 4G without UFSHCI CAP.64AS (bit 24), logs `DMA at 0x...`. CI `38905889883` success -> `xnu/out-0034`. **QEMU verified** (`research/q0034-hi`, ADT `research/q0034-hi.adt` --qemu --highmem, HFS RAM disk): phys_base 0x100000000, init PID 1 heartbeat, no panic; `max_mem` = `mem_size` = 0xfcc00000 read via QMP (`research/q0034-hi-mem`). Phone images: `shim/out/shim-boot-0034hr.img` (read-only) / `-0034hw.img` (+ufsrw=1 rootrw=1), ADT `shim/out/sweet-0034hi.adt` (asmb SIP + sweet-ufs + highmem). PHONE RISK: unknown runtime TZ/XPU protection in the upper bank would show as an instant reset; fall back to 0033r/w. Watchdog ruled out for the overnight reset: msm-watchdog bark is 20 s (qcom,bark-time 0x4e20) yet panic screens stay up for many minutes.

- **Offline research 2026-10-16 (user away, phone unavailable). Images rebuilt** `shim/out/shim-boot-0033r.img` / `-0033w.img` now also carry `wdt_test=no_user_checkin`. NEXT ON PHONE: boot 0033r (expect past in6_nigroup), then 0033w (first writes: rw root fixes HFS link-chain bits itself and gives /var for launchd sockets /var/run/syslog, /var/run/lockdown.sock).
- **launchd.plist** (`/System/Library/xpc/launchd.plist`, compiled; 532 daemons, 66 RunAtLoad/KeepAlive, list in scratchpad `early-daemons.txt`). `_PanicOnCrash` daemons: containermanagerd/usermanagerd (InternalOnly), lockdownd/remoted/trustd/remotepairingdeviced (AutomationOnly), **watchdogd unconditional** (KeepAlive SuccessfulExit=false). watchdogd needs IOKit `IOWatchdog` kext service; if absent it exits only when `kern.hv_vmm_present` (ADT `/defaults/vmm-present`, hvg_sysctl.c) or with boot-arg `wdt_test=no_user_checkin` ("detected testing boot-args to not run, exiting"; reads kern.bootargs). Using the boot-arg (vmm-present would change many daemons; keep as an option).
- **GUI path research (QuartzCore in the shared cache, `ipsw dyld str CACHE STR`, ~10 s/search):** CA::WindowServer has IOMFBServer/IOMFBDisplay (Apple DCP/IOMobileFramebuffer), AppleCLCDDisplay, AppleRGBOutDisplay, **VirtualServer/VirtualDisplay** and **MemorySurface**, EAGLServer. Renderers: CA::OGL::MetalContext, GLContext and a **CPU software rasterizer CA::OGL::SW** (samplers/blend modes; "image is too large for software renderer"). Env knobs: `CA_ENABLE_OGL`, `CA_DISPLAY_TYPE`, `CA_FORCE_LOCAL_SERVER` (249 CA_* vars). Hypothesis (unverified): backboardd's render server could run a VirtualServer/MemorySurface with the SW renderer and we copy the surface to the ABL framebuffer -> needs disassembly of CA::WindowServer server creation. Expected other GUI walls: IOSurface (closed-source kext; needs a reimplementation), IOMobileFramebuffer user client, IOHID touch events, AppleKeyStore/keybag (SEP) for lock state, MobileGestalt answers (AppleCLCD etc.).

- **0032r RESULT (boot 05:07:50 UTC, `research/boot0032r.log`, photo IMG_20261016_071200): SHARED CACHE MAPPED, LAUNCHD RUNS.** With SIP relaxed (ADT asmb) the `not in trust cache` lines are only warnings for every subcache (.31 ... .42.dyldlinkedit); no SIP rejection; libSystem loads; launchd configures networking (`skip attaching fsw to lo0 using legacy TX model`) -> kernel data abort far 0x28 in `SHA1Init` (symbolized as sha1_init) from `in6_nigroup` (IPv6 on lo0): g_crypto_funcs NULL. Kernel addresses are unslid: `~/swift/usr/bin/llvm-symbolizer --obj=KERNEL ADDR` works directly.
- **0032** BearSSL SHA-1 (`0032-sweet-bearssl-sha1.patch`), **0033** BearSSL SHA-384/512 (`0033-sweet-bearssl-sha384-sha512.patch`, BearSSL ctx stored in SHA512_CTX, static-asserted to fit; ubc_subr.c uses SHA-384 for code directories). `0020-stage-bearssl.sh` now also stages hash/sha1.c, hash/sha2big.c, codec/{dec,enc}{32,64}be.c. CI `38854909053` success (0032-only run `38854802073` superseded). Kernel `xnu/out-0033` (SHA1Init -> _br_sha1_init verified by disassembly; nm symbols have a leading underscore). Images (ADT sweet-0032): `shim/out/shim-boot-0033r.img` (read-only), `shim-boot-0033w.img` (+ufsrw=1 rootrw=1). Still NULL g_crypto_funcs users: des, chacha20poly1305, rsa, aesxts, rand, flow_divert.
- `research/check-patch-order.py` now skips patches touching CI-staged sweet_hfs sources (0031) instead of stopping.

- **0031r RESULT (boot 05:03:52 UTC 2026-10-16, `research/boot0031r.log`, photo IMG_20261016_070508): SHARED CACHE FOUND.** dyld now opens `dyld_shared_cache_arm64` (v2 image hard links), kernel refuses to map it: `shared_region: ... map(...'dyld_shared_cache_arm64'): not in trust cache` -> `vnode is not SIP-protected` (vm_unix.c: macOS arm64 path needs trust cache, else root-owned + SF_RESTRICTED unless CSR_ALLOW_UNRESTRICTED_FS) -> `dyld cache '(null)' not loaded: syscall to map cache into shared region failed` -> libSystem not loaded -> coredump to /cores fails error 30 (EROFS) -> panic initproc failed -> "MACH Reboot" (spins; screen kept). Lots of `hfs: set hardlink bit on vol=iOSRoot cnid=... linkid=...` spam (Linux-made hard links lack the link-chain bit; read-only mount cannot persist the fix). FIX: ADT `/chosen/asmb` with `lp-sip0`=0x6f (u64; incl. CSR_ALLOW_UNRESTRICTED_FS) and `lp-sip1`=1 (unauthenticated root), `tools/mkadt.py` -> `shim/out/sweet-0032.adt`. Images with kernel 0031: `shim/out/shim-boot-0032r.img` (read-only) and `shim-boot-0032w.img` (+ufsrw=1 rootrw=1).

- **2026-10-16 morning:** userdata now = **v2** image (`diff-v1-v2.simg` flashed 21:06:50 UTC 2026-10-15, OKAY, `research/flash-userdata-diff-v2.log`); future diffs use `ios16-root-20H392-v2.img` as OLD. Booted `shim-boot-0029k.img` (ignition_level=1) right after (`research/boot0029k-v2.log`); **no photo** (user asleep). Next morning the phone was in PixelOS recovery = some hardware reset (ABL then booted Android, which cannot use userdata). OBSERVATION: our kernel cannot reset the SoC itself (`PE_halt_restart` is never set; reboot/halt print "MACH Reboot"/"CPU halted" and spin), so the reset came from outside XNU: Qualcomm watchdog or a TZ/XPU violation. Unknown which; re-boot 0029k and watch/video until the reset. Do NOT tap factory reset/format data in recovery (would wipe the iOS image).
- **0030** (`xnu/patches/0030-sweet-ufs-writes.patch`, CI `38852655542`): UFS WRITE(10) + read-modify-write for partial 4 KiB blocks + SYNCHRONIZE CACHE (DKIOCSYNCHRONIZE), only with boot-arg `ufsrw=1`; `ufs_write_blocks` re-checks partition bounds before every write (only place data goes out).
- **0031** (`xnu/patches/0031-sweet-read-write-root.patch`, CI `38852837176`): boot-arg `rootrw=1` clears MNT_RDONLY before the root mount (no data volume on sweet: /private/var is on the root; image has no /etc/fstab); Apple HFS accepts a dirty non-journaled ROOT read-write on SWEET (logs "mounting dirty non-journaled root read-write"). Later: journaled HFS for crash safety. Kernel `xnu/out-0031` (CI `38852837176` success, 5m31s; 0030 run cancelled by the newer push). Boot images (phone ADT `sweet-0028.adt`, ramdisk byte-matched): `shim/out/shim-boot-0031r.img` = 0029k args (read-only, ignition_level=1) and `shim/out/shim-boot-0031w.img` = same + `ufsrw=1 rootrw=1`. PLAN: boot 0031r first and film until the reset (diagnose overnight reset), then 0031w (first ever writes to userdata; v2 image on the SSD is the restore source). `research/check-patch-order.py` cannot check 0031 (staged sweet_hfs files are not in its index); CI stage scripts run first, so CI is the check.

- **ignition_level=1 result** (boot 21:01:39 UTC, `research/boot0029k.log`, photo IMG_20261015_230308): preboot/cryptex stages skipped (need >= 2/3), `dylib_cache: finding shared cache on system volume: ignition level = 1, search root fd = 4, subpath = System/Library/Caches/com.apple.dyld/` -> not found -> `ignition boot failed: 19` -> no shared cache -> libSystem not loaded. FIX IN PROGRESS: image v2 = copy of the flashed image + `/System/Library/Caches/com.apple.dyld/` with HARD LINKS to the 44 cryptex cache files (no extra space; avoids symlink-following doubts), then `tools/sparsediff.py ios16-root-20H392.img ios16-root-20H392-v2.img diff.simg` and flash only the diff. Boot with `ignition_level=1` (shim-boot-0029k.img).
- **ignition_level=0 result** (boot 20:58:07 UTC, `research/boot0029j.log`, photo IMG_20261015_230037): all stages skipped as "ignition level insufficient" (hello/preboot/cryptex1 sniff >= 2, select os cryptex path/graft >= 3, **dyld_cache >= 1**), `ignition boot failed: 89`, "ignition partially disabled", then same `Library not loaded: /usr/lib/libSystem.B.dylib (no such file, no dyld cache)`. => dyld gets the shared cache directory from ignition's dyld_cache stage. Next: `ignition_level=1` (`shim/out/shim-boot-0029k.img`) to skip preboot/cryptex stages but run dyld_cache; its log "finding shared cache on %s ... subpath = %s" will show where it searches. If it searches rootfs /System/Library/Caches/com.apple.dyld, add a symlink there (image rebuild; consider a diff-only sparse flash tool to avoid rewriting 12 GB).
- **APPLE dyld/launchd RUNNING (libignition) with `unentitled_ios_sim_launch=1`** (boot 20:53:24 UTC, `research/boot0029i.log`, photo IMG_20261015_225617): kernel prints "Allowing spawn of iOS binary ... boot-arg set to true"; `shared_region: ... check_np ... vm_shared_region_start_address() failed` (no region yet, normal); dyld's built-in **libignition** (Darwin Ignition Sequence 1.0.0, libignition-51~1974; prints rd=ufsroot0, hardware target sweet, ignition level 0x5, platform 0x2, boot spec local, 7 stages): `hello from launchd.1` -> `preboot: mounting preboot` -> `failed to lookup preboot: 25` (ENOTTY: looks for a separate Preboot volume by role) -> ignition fails -> dyld `Library not loaded: /usr/lib/libSystem.B.dylib ... (no such file, no dyld cache)` -> launchd exit -> panic initproc failed. dyld boot-args found via strings: `ignition_level`, `ignition_force_dylib_root` (forced rootfs/livefs/cryptex fallback), `ignition_halt_after`, `ignition_live_app_graft`; dyld cache search paths include /System/Cryptexes/OS, /System/Volumes/Preboot/Cryptexes/OS/, /private/preboot/Cryptexes/OS/ (present in our image). Next try `ignition_level=0` (`shim/out/shim-boot-0029j.img`).
- **APPLE launchd EXECUTED FROM UFS (2026-10-15).** Flashed iOS image: `img2simg` -> `ios16-root-20H392.simg` (12.1 GB) then `fastboot -S 512M flash userdata ...simg` (24 chunks, 307 s, `research/flash-userdata-ios16.log`; a raw-image flash was killed by earlyoom at 2.6 GB RSS - always flash the sparse image). ABL fastboot hung on getvar after the flash; power+vol-down fixed it. Boot 0029u 20:49:04 UTC (`research/boot0029u-ios16.log`), photo IMG_20261015_225134: `hfs: mounted iOSRoot` -> load_init_program /sbin/launchd -> panic `unexpected SIGKILL of launchd (CS_KILLED) with reason -- namespace 9 code 0xe` = OS_REASON_EXEC / EXEC_EXIT_REASON_WRONG_PLATFORM: our kernel is XNU_TARGET_OS_OSX, iOS-platform binaries are "alien" and refused unless spawn attr platform set or DEVELOPMENT TUNABLE `unentitled_ios_sim_launch`. Next try: same kernel, cmdline + `unentitled_ios_sim_launch=1` (`shim/out/shim-boot-0029i.img`). LONGER TERM: macOS-config kernel marks iOS maps alien (vm_map_mark_alien) and differs from iOS in many policies; an iPhoneOS-config kernel build may eventually be needed.
- **iOS 16 ROOT IMAGE BUILT:** `/run/media/dipa/android/ios-sweet-ipsw/ios16-root-20H392.img` (16 GiB case-sensitive HFS+, label iOSRoot, 12 GB used, fsck OK after `fsck.hfsplus -y` rewrote 32 non-ASCII localized WorkflowKit Shortcut names Linux decomposes differently). Built by `tools/mkiosroot.sh OS.dmg SYSTEMOS.dmg APPOS.dmg OUT.img [SIZE]` (needs sudo; apfs-fuse as root; OS dmg is UDIF -> link must end .dmg). Contents: iPhone X 20H392 OS root + SystemOS cryptex at /private/preboot/Cryptexes/OS (so /System/Cryptexes/OS -> cache, 44 files, dyld_v1 arm64) + AppOS at .../App. /sbin/launchd and /usr/lib/dyld root:wheel 0755. NEXT: (confirm) `fastboot flash userdata ios16-root-20H392.img` (auto-sparse), boot 0029u (rd=ufsroot0) -> Apple launchd attempt.
- **MILESTONE ON HARDWARE: BOOT FROM INTERNAL FLASH.** 0029 CI `38797924912` PASSED, `xnu/out-0029` SHA256 `a68bc847...2a37`. Image `shim/out/shim-boot-0029u.img` (payload-0029u = 0029 kernel + `shim/out/sweet-0028.adt` + `rd=ufsroot0`, NO RAM disk). Boots 20:01:34 and 20:12:37 UTC (`research/boot0029u*.log`), photo IMG_20261015_221403: `SWEET UFS: "userdata" on LUN 0: first block 0x2b8c00, 109643 MiB, read-only` -> `BSD root: ufsroot0, major 1, minor 0` -> `hfs: mounted SweetRoot on device b(1, 0)` -> `SWEET: root volume is not authenticated (error 25); continuing unsealed` -> `load_init_program ... /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> heartbeat (ran for minutes unattended). userdata currently holds the 8 MB `research/root-hfs.img`. NEXT: build a multi-GB HFS+ image with the iOS 16 (iPhone X 20H392) userland (OS rootfs + SystemOS cryptex contents incl. dyld shared cache at /System/Library/Caches/com.apple.dyld; preserve modes/owners/symlinks; decompress LZBITMAP via apfs-fuse), flash it to userdata (sparse, needs user OK), then try Apple's dyld/launchd. Driver is read-only (root mounts RDONLY), fine for first launchd attempts.
- **userdata FLASHED with the 8 MB HFS test volume** (user said "flash it", 2026-10-15 19:53:17 UTC, `research/flash-userdata-hfs-test.log`: `fastboot flash userdata research/root-hfs.img` OKAY; pre-checks: one sweet device, partition-size:userdata 0x1AC4BFB000, partition-type f2fs, image fsck OK, SHA256 3626ea69...). Android userdata is now destroyed (expected/approved). Boot 0028u at 19:53:20 (`research/boot0028u-hfs.log`), photo IMG_20261015_215541: `BSD root: ufsroot0` -> **`hfs: mounted SweetRoot on device b(1, 0)` from internal UFS** -> panic `rootvp not authenticated after mounting @bsd_init.c:931` (arm64 macOS-config requires FSIOC_KERNEL_ROOTAUTH sealed root for non-ramdisk roots). Patch **0029** (`dd1c284`): SWEET logs `SWEET: root volume is not authenticated (error N); continuing unsealed` instead of panicking (Apple configs keep the panic; pivot_root still requires auth). CI **`38797924912`** running. Next: download out-0029, phone image with sweet-0028.adt + rd=ufsroot0 (no RAM disk), boot -> expect init from UFS.
- **UFS ROOT DRIVER VERIFIED ON HARDWARE (read-only).** 0028 CI `38796139570` PASSED, `xnu/out-0028` SHA256 `8b981640...9da6`; QEMU HFS RAM-disk regression `research/q0028-hfs` still runs init. Phone boot 2026-10-15 19:50:24 UTC (`research/boot0028u.log`, image `shim/out/shim-boot-0028u.img`, phone ADT `shim/out/sweet-0028.adt` with /sweet-ufs, NO RAM disk, `rd=ufsroot0`), photos IMG_20261015_215151/215220: `SWEET UFS: "userdata" on LUN 0: first block 0x2b8c00, 109643 MiB, read-only` -> `BSD root: ufsroot0, major 1, minor 0` -> `hfs_ValidateHFSPlusVolumeHeader: unknown Volume Signature : f188` (Android-encrypted data, as expected) -> `cannot mount root, errno = 19`, kernel retries mountroot (no panic). Nothing written to flash. NEXT (destructive, needs user confirmation right before): `fastboot flash userdata research/root-hfs.img` (8 MB HFS with test init) then boot rd=ufsroot0 -> expect init from internal flash.
- **PATCH 0028 (`33aceac`): XNU read-only UFS root device**, CI **`38796139570`** running (next artifacts xnu/out-0028, research/bt29, run29.log). `bsd/dev/sweet_ufs.c`: reuses ABL's UFSHCI state (like the shim probe), takes over UTRL at a kmem_alloc_contig region (DMA layout: UTRL 0x0, UCD 0x1000, 1 MiB bounce 0x4000), verifies UTRLBA readback before any doorbell, IE=0 polled, one SCSI cmd at a time on LUN0 (TUR x3, READ(10) via bounce, PRDT 256 KiB chunks), flush_dcache64 by PA around each command (host not dma-coherent per DT), finds GPT partition by name (`ufsroot=` boot-arg, default `userdata`), exposes `/dev/ufsroot0`/`rufsroot0` (512-byte logical sectors, physical 4 KiB, DKIOC* ioctls), refuses writes (EROFS). IOKitBSDInit: `rd=ufsroot0` -> sweet_ufs_rootdev() (lazy init) else panic. ADT: `tools/mkadt.py` adds `/sweet-ufs` reg <0x1d84000 0x3000> for the PHONE only (not --qemu). Local compile OK, imports resolve. Sandbox research/bt28 (pre0028 originals). FIRST PHONE TEST PLAN (non-destructive): boot 0028 with phone ADT + `rd=ufsroot0` and NO RAM disk: expect `SWEET UFS: "userdata" on LUN 0: first block 0x2b8c00, 109643 MiB` + `BSD root: ufsroot0`, then root mount failure (userdata is still Android-encrypted) -> panic. That validates the driver before flashing an HFS image into userdata (needs explicit user confirmation at that time).
- **SUPERSEDES the 64 GiB iosroot GPT plan: user said "u can delete android" (2026-10-15).** Use the existing `userdata` partition (LUN0 sda34, 4K LBA 0x2B8C00, 0x1AC4B MiB ~107 GiB) directly as the iOS root: NO GPT changes. Keep bootloaders, recovery (OrangeFox), modem/persist/fsg/modemst untouched. Write the HFS image later with `fastboot flash userdata` (sparse, auto-split under the 768 MiB limit). Android will no longer boot normally (expected; reinstallable). Order: XNU UFS driver first, read-only against the current GPT; flash only once it can locate userdata. Nothing erased yet.
- **DECIDED (user, 2026-10-15): 64 GiB `iosroot` on LUN0 (sda), taken from userdata (wipes Android user data; Android/super kept).** Planned GPT (4K LBAs): userdata 0x2B8C00..0xD7D6FF (~43 GiB, keep type/unique GUIDs and attributes); iosroot 0xD7D700..0x1D7D6FF (0x1000000 blocks = 64 GiB, 1 MiB aligned); backup GPT area unchanged. Procedure: user backs up phone data -> boot OrangeFox recovery (adb) -> back up GPT (sgdisk --backup + raw dd of LBA 0-5 and last 6 blocks) to research/ -> sgdisk edit -> Format Data -> verify Android boots to setup. NOT EXECUTED YET.
- **INTERNAL UFS WORKS FROM THE SHIM (read-only), user authorized internal-UFS approach incl. flashing (2026-10-15, "i allow everything").** Shim probe `shim/ufs.c` (commit `12ed3ed` + filter): ufshc@1d84000 is UFSHCI 2.1 (ver 0x210, cap 0x1587031F, 32 slots), ABL leaves HCE=1, HCS=0x10F (device present, lists ready, UIC ready); probe takes over UTRL at its own buffer (verifies UTRLBA readback before any doorbell), TEST UNIT READY/READ CAPACITY/READ(10) all succeed. LUN0 = 0x1D7D800 x 4 KiB (~126.6 GB), valid GPT (64 entries at LBA 2). Photos IMG_20261015_212916/213325/213429. Big LUN0 partitions (start in 4K LBAs / MiB): super 0xCA00/0x2200 (8.5 GiB), logdump 0x22CA00/64, minidump 0x230A00/128, rawdump 0x238A00/128, recovery 0x240C00/128, cache 0x248C00/384 ext4, exaid 0x260C00/384, cust 0x278C00/1024 ext4, **userdata 0x2B8C00/0x1AC4B MiB (~107 GiB), fs unreadable = encrypted (metadata encryption)**. cache..cust contiguous = only 1.75 GiB (too small for iOS ~10+ GiB). Plan needing user consent: shrink userdata in GPT (wipes Android data) and add an `iosroot` partition at the end of LUN0. LUNs 1-5 not listed yet (sdb..sdf backed up in backup/lun).
- **fastboot limit measured (2026-10-15, read-only getvar):** `max-download-size: 805306368` (768 MiB); `max-fetch-size` unsupported; `is-userspace: no` (ABL fastboot). A `fastboot boot` image (shim+kernel+RAM disk) must be < 768 MiB, so the 2.5 GiB iOS shared cache cannot ride in the boot RAM disk even if XNU gets all RAM. Real userland needs storage access (UFS driver, or USB host) or a much smaller cache. Unlocking full RAM is still needed later (GUI).
- **iOS 16 USERLAND SOURCE (Claude, 2026-10-15).** Chose **iPhone X (iPhone10,3/10,6, D22/D221AP)** iOS **16.7.16 (20H392)** over iPhone 8: same A11 (no PAC -> plain arm64, runs on Kryo 470/ARMv8.2), last iOS for A11; X userland is home-button-less and tall-screen (1125x2436 vs sweet 1080x2400), better fit for later GUI. Note the X has its OWN SystemOS cryptex (different digest from iPhone 8's). IPSW URL in `research/ipsw-x/URL.txt` (+ BuildManifest). Images on the user's external SSD (NOT in git, do not format that disk: it holds the user's photos): `/run/media/dipa/android/ios-sweet-ipsw/iPhone10,3_16.7.16_20H392/` — `087-86593-047.dmg` = Cryptex1,SystemOS (2,743,074,816 B), `087-86698-044.dmg` = OS rootfs (4,730,814,044 B), both zip CRC-32 verified, plus Firmware/*.root_hash/.trustcache/.mtree. AppOS cryptex is 087-86715-047.dmg (10 MB, same as iPhone 8).
  - Images are raw APFS; files use LZBITMAP (decmpfs type 14). 7z cannot decode. Tools: `ipsw` 3.1.738 (AUR ipsw-bin, user-approved) needs apfs-fuse on Linux; **apfs-fuse** built in user space (system cmake broken: cmake 4.4.4 wants libjsoncpp.so.27, jsoncpp 1.9.6 installed = partial upgrade, NOT fixed) with pip cmake + `-DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_CXX_FLAGS="-include cstdint"`, installed to `~/.local/bin/apfs-fuse` (+apfs-dump-quick). Mount via a comma-free symlink (apfs-fuse splits options on ',' in `iPhone10,3`; exFAT has no symlinks -> put link elsewhere): `apfs-fuse LINK/087-86698-044.dmg MNT` -> `MNT/root/...`; unmount `fusermount3 -u MNT`.
  - Verified from headers: `dyld_shared_cache_arm64` magic `dyld_v1   arm64`; `/sbin/launchd`, `/usr/lib/dyld` = cputype 0x100000c subtype 0 (plain arm64). libSystem exists only inside the cache.
  - **BLOCKER for real userland via RAM disk:** shared cache = 3.10 GiB in 44 files (~2.5 GiB without the 592 MB `.symbols`), but the kernel manages only 1.20 GiB (0xb0000000..0xfd000000). Options: (A) give XNU the phone's full ~6 GB (banks 0x80000000+2G and 0x100000000+0xfcc00000, carve-out holes need pmap support) AND check fastboot max-download-size for a multi-GB boot image; (B) storage driver (Qualcomm UFS) to read a root from flash (no flashing allowed: would need a file/partition strategy); (C) run against individual dylibs extracted from the cache (uncertain).
- **MILESTONE ON HARDWARE: HFS+ ROOT FILESYSTEM -> PID 1.** Boot 2026-10-15 18:22:12 UTC (`research/boot0027b.log`, image `shim/out/shim-boot-0027b.img`), photo `IMG_20261015_202334.jpg`: `BSD root: md0` -> `hfs: mounted SweetRoot on device b(1, 0)` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> repeated `SWEET init: still alive`, no panic. Kernel 0027 (built-in Apple OSS HFS + BearSSL MD5), init with SP alignment fix. NEXT: real iOS 16 userland on the HFS image (dyld, libSystem/dyld shared cache, launchd). Known gaps: entitlements (none granted), SHA-1/SHA-384/512 providers, no storage driver (RAM disk only), root mounted read-only.
- **PHONE HFS ROOT (0027) + SIGBUS ROOT-CAUSED.** Phone boot 2026-10-15 17:49:06 UTC (`research/boot0027.log`, photo `IMG_20261015_200031.jpg`): `hfs: mounted SweetRoot on device b(1, 0)` (HFS works on hardware), init printed its first line, then `pid 1 exited -- exit reason namespace 2 subcode 0xa` = SIGNAL/SIGBUS -> `initproc failed to start` panic. Diagnostic boot 18:08:13 UTC (`research/boot0027d.log`, image `shim/out/shim-boot-0027d.img`, diag init `research/diag-init` from scratch diag-init.S with [a][b][c] markers, `cs_debug=1`; photo `IMG_20261015_201547.jpg`): output `PID [a][b]` then SIGBUS -> fault at first `strb w21,[sp]`; no code-signing messages. Cause: kernel enters a static binary with sp at argc, not necessarily 16-aligned (depends on arg/apple string lengths, differs mockfs vs HFS); EL0 SP alignment check -> EXC_ARM_SP_ALIGN -> SIGBUS (sleh handle_sp_align). QEMU does not enforce SP alignment. NOT a kernel bug: real binaries start in dyld which aligns. Fix `1a8fc15`: sweet-init aligns sp at entry. Rebuilt `research/root-hfs.img`, QEMU `research/q0027-hfs2` OK. Phone image `shim/out/shim-boot-0027b.img` SHA256 `098ba46c...c5c` (payload-0027b, ramdisk match check-0027b) ready, awaiting FASTBOOT. Lesson: Assembly `;` is a comment in Apple arm64 asm (use .macro, not ;-joined #define).
- **HFS ROOT WORKS (QEMU).** 0027 CI `38779441895` PASSED, `xnu/out-0027` SHA256 `a8643886...5f6a`. QEMU `research/q0027-hfs` (RAM disk = `research/root-hfs.img`, rd=md0): `BSD root: md0` -> `hfs: mounted SweetRoot on device b(1, 0)` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` + heartbeat, no panic. Phone image `shim/out/shim-boot-0027.img` (payload-0027 = 0027 kernel + sweet-0021.adt + root-hfs.img + rd=md0, ramdisk byte-match check-0027) ready; awaiting FASTBOOT for phone test.
- **HFS ROOT WORK (Claude), patches 0026-0027.**
  - 0026 (`f0e990c` + link fix `64c96f4`): Apple OSS **hfs-627.100.6** (commit `31d5ec238dfab485e78a9a30b8b92d13e8914f03`, paired with xnu-8796.141.3 in macos-135 release.json) staged by `xnu/patches/0026-stage-hfs.sh` into `bsd/sweet_hfs` (core + hfs_encodings; AppleKeyStore include/key prototypes guarded by CONFIG_PROTECT; SDK TargetConditionals copied). New config option `sweet_hfs` (MASTER + MASTER.arm64.sweet); 40 `optional sweet_hfs` files; Makefile.template foreach adds `_CFLAGS_ADD = -include sweet_hfs_compat.h -I...` (MUST come after kernel -D flags; compat undefs BSD/XNU_KERNEL_PRIVATE and the CONFIG_* HFS tests so kext-config.h decides: macOS profile, no content protection). `sweet_hfs_iokit.c` replaces hfs_iokit.cpp/hfs_encodings_kext.cpp: `sweet_hfs_register()` called in bsd_init after vfsinit (encodings init, vfs_fsadd VFS_TBLCANMOUNTROOT, zones, sysctls); is_ejectable 0, iterate_media none, serial KERN_NOT_SUPPORTED, OSKextGetCurrentLoadTag -> kOSKextInvalidLoadTag (renamed via compat macro). hfs_encodings' own `hfs_allocated` renamed per object (separate kexts on Apple; first CI `38777325964` failed on that duplicate at link). mockfs now validates Mach-O magic (its TODO) so non-Mach-O roots fall through to HFS (new fs entries come AFTER mockfs in vfsconf). CI `38778133720` PASSED, `xnu/out-0026` SHA256 `0b49170c...701a`, prints `SWEET HFS: hfs-627.100.6 registered`.
  - HFS+ image: `research/root-hfs.img` (8 MB, mkfs.hfsplus from AUR hfsprogs installed with user approval; loop-mounted with sudo; /sbin/launchd = research/sweet-init, /dev; fsck.hfsplus OK). QEMU `research/q0026-hfs`: `BSD root: md0` then data abort in MD5Init from hfs_getvoluuid (mount computes volume UUID).
  - 0027 (`14bf2b7`): 0020 stager also copies BearSSL hash/md5.c + codec/dec32le.c/enc32le.c; `corecrypto_md5.c` SWEET branch converts MD5_CTX <-> br_md5_context around br_md5_* calls; wrappers sweet_md5.c/sweet_dec32le.c/sweet_enc32le.c. Host test 40/40 match md5sum. CI **`38779441895`** running.
  - Local tooling: `tools/xnu-cc.py` has `XNU_CC_POST` (flags after logged ones). Sandbox `research/bt28/xnu` = 0025 CI tree + 0026/0027 edits; originals `research/pre0026`, `research/pre0027`. HFS local objects `research/hfs-objs`. Checker entries updated to bt28.
  - SHA-1 / SHA-384/512 still have no provider.
- **MILESTONE ON HARDWARE: USERSPACE PID 1 RUNS ON THE PHONE.** Boot 2026-10-15 17:16:00 UTC (`research/boot0025.log`: send OKAY0.410s, boot OKAY0.135s), image `shim/out/shim-boot-0025.img` SHA256 `9dbfa0b1...89db0`. Photo `IMG_20261015_191733.jpg`: `BSD root: md0` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> repeated `SWEET init: still alive` (5 s heartbeat), no panic. Kernel 0025 + mockfs RAM disk + built-in no-entitlements AMFI. No flashing performed.
- **NEXT (toward real iOS userland):** real root filesystem with real binaries. Options: (a) build Apple OSS `hfs` (macOS 13.5 tag `hfs-627.100.6`) into SWEET like libpthread, then an HFS RAM disk image; (b) iOS 16 dyld + libSystem/dyld shared cache from the IPSW (needs APFS or repacking onto HFS). Expected hurdles: entitlements (sweet_amfi grants none), SHA-1/MD5/SHA-384/512 providers (BearSSL), missing kexts/daemons. Current init is a static test program, not launchd.
- **MILESTONE: USERSPACE RUNS (QEMU).** 0025 CI `38774788048` PASSED, `xnu/out-0025` SHA256 `5496069b...4877`. QEMU `research/q0025-rd` (150 s, no panic): `BSD root: md0` -> `load_init_program: attempting to load /sbin/launchd` -> `*** SWEET userspace: init running as PID 1 ***` -> `SWEET init: still alive` every 5 s. Exec, ad-hoc SHA-256 code signature, syscalls, devfs /dev/console, select timeouts all work. Phone image prepared: `shim/out/shim-boot-0025.img` 16,515,072 bytes SHA256 `9dbfa0b15140c0bd733a16c4f727f6a7df44a8741f98d8e266d5f2fa4f689db0` (payload-0025 = 0025 kernel + sweet-0021.adt + research/sweet-init + rd=md0; ramdisk byte-match check-0025). Waiting for user to put phone in FASTBOOT.
- **0024 CI `38773277811` PASSED**, `xnu/out-0024` SHA256 `a0ba964b...4348`. QEMU `research/q0024-rd` and **PHONE (boot 2026-10-15 17:05:55 UTC, `research/boot0024.log`, image `shim/out/shim-boot-0024.img` SHA256 `cf3dac86...6964`, 16,510,976 bytes, payload `shim/out/payload-0024.bin` = 0024 kernel + `shim/out/sweet-0021.adt` + RAM disk `research/sweet-init` + rd=md0; ramdisk byte-match `check-0024`)** agree: `Added memory device md0`, `BSD root: md0`, `load_init_program: attempting to load /sbin/launchd`, then data abort in accelerate_entitlement_queries (PC 0x...77d2458, FAR 0x1a0) = NULL AMFI interface. Photo `IMG_20261015_190715.jpg`. RAM disk root is physically verified.
- **0025 (`2518c79`)**: new `bsd/kern/sweet_amfi.c` registers a built-in AMFI interface at EARLY_BOOT/MIDDLE: no entitlements (adjustContextWithoutMonitor succeeds without creating a context, queries KERN_DENIED, copies NULL/KERN_NOT_FOUND, get_xml/transmuted false); WithMonitor KERN_NOT_SUPPORTED; OSEntitlements_query and query_context_to_object panic explicitly (CoreEntitlements closed; no kernel caller); TrustCache version 0 (0015 keys on trust_cache_rt==NULL, img4 absent -> still unavailable); CoreEntitlements table zero (PMAP_CS only). Compiles locally; checker updated (bt27 entries). CI **`38774788048`** running. Next artifacts `xnu/out-0025`, `research/bt29`, `research/run29.log`. Real iOS binaries will need real entitlements later (no OSS CoreEntitlements exists).
- **0021-0024 RAM-disk-root iteration (Claude), QEMU only so far, no new phone boot since 0020.** Each kernel tested with `tools/mkpayload.py KERNEL research/q0021.adt OUT --ramdisk research/sweet-init --cmdline "debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress rd=md0"` then `tools/qemu-sweet.py OUT DIR --secs 150 --kernel KERNEL --fail-on-panic` (PATH needs ~/swift/usr/bin for llvm-nm). Fresh ADTs: `research/q0021.adt` (QEMU), `shim/out/sweet-0021.adt` (phone).
  - 0021 CI `38769532000` PASSED, `xnu/out-0021` SHA256 `2b7500a1...962e`, `research/bt25`/`run25.log`. QEMU `research/q0021-rd`: md0 root, then assert `iomediaClass` in IOService::publishHiddenMedia.
  - 0022 (`20ece9c`, publishHiddenMedia without IOMedia class) CI `38770666158` PASSED, `xnu/out-0022` SHA256 `a4d0e787...30c5`, `research/bt26`/`run26.log`. QEMU `research/q0022-rd`: data abort in SHA256_Init (NULL g_crypto_funcs) from vm_kernel_addrhash_internal.
  - 0023 (`c8089d1`, libkern SHA256_Init/Update/Final use built-in ccsha256_ltc_di + ccdigest_init/update on SWEET; also serves code-signing SHA-256; SHA-1/MD5/SHA-384/512 still have NO provider - BearSSL from 0020 could supply them later) CI `38771876423` PASSED, `xnu/out-0023` SHA256 `d763fed7...1003`, `research/bt27`/`run27.log`. QEMU `research/q0023-rd`: **mockfs mounted md0, `load_init_program: attempting to load /sbin/launchd`**, then panic `mockfs_fsnode_vnode failed to create fictitious pages ... rvalue = 5` (mockfs.c:351).
  - 0024 (`3293c80`): mockfs used memdev mi_base (4K page number of a VIRTUAL kernel address for IOKit RAMDisk, truncated to 32 bits) << PAGE_SHIFT as a physical address. Now zero-copy pager mapping only when mi_phys (with 4K units); virtual md uses pagein/blockmap/strategy -> memdev bcopy. memdev's own mdPhys path assumes 4K ppnums (unsafe on 16K arm64), so do NOT switch the RAMDisk to physical. CI **`38773277811`** running. Next artifacts `xnu/out-0024`, `research/bt28`, `research/run28.log`.
  - Sandboxes: bt25/bt26/bt27 contain the next patch's edited files; pristine copies in `research/pre0022`..`pre0024`.
- **PATCH 0021 (Claude): RAM disk root via mockfs -> first userspace program.** Commits `9c37771` (initial; CI `38768500280` FAILED: mockfs_fsnode.c kfree_type(mockfs_fsnode_t) typed-alloc static assert; local xnu-cc stubs `__builtin_xnu_types_compatible` so it can't catch this) and `193772f` (fix), CI **`38769532000`** running: https://github.com/dipa-studio/ios-sweet/actions/runs/38769532000. Next artifacts: `xnu/out-0021`, `research/bt25`, `research/run25.log`.
  - Kernel: `config/MASTER.arm64.sweet` FILESYS_BASE += `mockfs` (XNU's built-in FS: root device is itself a Mach-O, served as /sbin/launchd, plus /dev for devfs). Upstream mockfs bit-rot fixed: kalloc_type/kfree_type used the POINTER typedef mockfs_fsnode_t (nodes were 8 bytes) -> `struct mockfs_fsnode`. `IOService::setRootMedia` asserted IOBlockStorageDriver class exists (IOStorageFamily absent): SWEET-only, a missing class means root=NULL (same as IOSetImageBoot); Apple path keeps assert. All 21 patches apply (`research/check-patch-order.py`); 5 TUs compile locally with -DMOCKFS (`research/mockfs-objs`), imports resolve vs 0020 kernel. Sandbox `research/bt24/xnu` now holds 0021 versions of those 3 files; pristine 0020 copies in `research/pre0021`.
  - Tools: `tools/mkpayload.py --ramdisk IMAGE` appends IMAGE as an extra payload segment right after the kernel, moves kernel_end past it (shim unchanged: ADT+boot_args follow it, image stays below topOfKernelData), and adds ADT `/chosen/memory-map` `RAMDisk`=<phys,size>. Boot with `rd=md0`. Without --ramdisk output is byte-identical to existing 0020 QEMU and phone payloads (verified). `tools/sweet-init.S` + `tools/mkinit.py`: PIC static init (open /dev/console, print PID, heartbeat every 5 s via select, never exits) wrapped into a static arm64 Mach-O (__PAGEZERO, __TEXT@0x100000000, LC_UNIXTHREAD, ad-hoc SHA-256 CodeDirectory v0x20400, 4K pages). Build: `~/swift/usr/bin/clang -target arm64-apple-ios16.0 -c tools/sweet-init.S -o X.o && tools/mkinit.py X.o research/sweet-init` (ld64.lld cannot link static iOS). Signature not verified by a real codesign; the kernel will tell.
  - QEMU with 0020 kernel + RAM disk (`research/q0020-rd.bin`, rd=md0, 150 s `research/q0020-rd150`): `Added memory device md0`, **`BSD root: md0, major 1, minor 0`** (plumbing works), then the setRootMedia assert (now fixed in 0021). NOTE: QEMU needs >60 s to reach IOFindBSDRoot (60 s run showed nothing after stf0; likely RTC/inittodr wait), so use --secs 150.
  - NEXT: download 0021, QEMU 150 s with ramdisk; expect mockfs mount then init exec -> `*** SWEET userspace: init running as PID 1 ***`. Then phone boot with same payload (phone ADT shim/out/sweet-0020.adt pattern + --ramdisk + rd=md0).
- **0020 PHONE RESULT (user transcription of screen, 2026-10-15): KERNEL INIT COMPLETE, WAITING FOR ROOT.** After Skywalk self-tests PASSED, kminit, ifnet_attach lo0/gif0/stf0, screen prints `BSD`, then `Waiting on <dict><key>IOProviderClass</key><string>IOMedia</string><key>Content</key><string>Apple_HFS</string></dict>` and `Failed to write boot-picker-bringup-reason to NVRAM.` No panic. This is IOFindBSDRoot waiting for a root device (none exists); NVRAM warning is expected (no NVRAM driver). QEMU `cpu_idle` snapshot is presumably the same wait (not GDB-confirmed; milestone GDB run was cancelled by user since phone answered it). Draft `research/check-milestones20.gdb` (hbreaks inittodr/vfs_mountroot/IOFindBSDRoot/bsd_utaskbootstrap) left uncommitted/ignored.
- **NEXT MILESTONE: root filesystem -> launchd.** Plan: (1) RAM disk: shim places an image in RAM, ADT /chosen/memory-map `RAMDisk` entry, boot-arg `rd=md0` (XNU md driver). (2) HFS is a separate kext on Apple; build Apple OSS `hfs` (tag paired with macOS 13.5 in distribution-macOS macos-135 release.json) into SWEET like libpthread 0019. APFS is closed. (3) Minimal HFS image with iOS 16 launchd (later: dyld/shared cache; AMFI/code-signing absent will be a later hurdle). User's end goal is full iOS GUI.
- **0020 (AES) VERIFIED + PHONE BOOTED (Claude took over after Codex usage limit).** Actions `38765422261` (`ab9e23f`) PASSED; kernel `xnu/out-0020/kernel.development.sweet` checksum OK; buildtree `research/bt24`, log `research/run24.log`. Actual-kernel AES checks PASS (`research/check-aes20.gdb` / `.log`, 12 extra CBC cases match OpenSSL). 45s QEMU `research/q0020`: no panic, zero unknown glyphs, past old TCP/AES panic -> Skywalk self-tests PASSED -> bsd_autoconf kminit -> ifnet_attach lo0/gif0/stf0; final snapshot PC in `cpu_idle` (idle or waiting; NOT yet diagnosed, could be root-device wait). Image `shim/out/shim-boot-0020.img` 16,461,824 bytes SHA256 `775200cb02d95fc750981516b79d91dcdc96184bbe67a38f9d57c59b4a391828`, ramdisk byte-matches `payload-0020.bin` (`check-0020`). **Phone temporarily booted 2026-10-15 16:10:00 UTC**: one FASTBOOT product sweet, send OKAY0.407s, boot OKAY0.134s, total0.549s, exit0 (`research/boot0020.log`). Awaiting user photo; do not reboot the phone before it. NEXT: read photo; diagnose what QEMU waits on after stf0 (GDB backtrace of threads / longer run). Codex's STOP request below is complete.
- User requests STOP after completing the current0020 AES iteration (Actions/QEMU/phone), then leave a precise committed handoff for another AI. User says FASTBOOT ready again after0019 photo. Do not start a new blocker fix after this iteration.
- Goal: iOS16-generation XNU on Redmi Note10Pro sweet/SM7150. Always commit, use gh/Actions for kernel builds, keep this handoff current. Temporary fastboot boot only; preserve Android/backups. No userland/root filesystem boot yet.
- **Patch0020 update:** initial `e71098d` / Actions `38765012466` superseded by scalar-only compile flags. Added -mgeneral-regs-only to all six provider/BearSSL TUs and corecrypto_aes.c; object disassembly now confirms no SIMD. Updated implementation `ab9e23f`, Actions `38765422261` queued/running: https://github.com/dipa-studio/ios-sweet/actions/runs/38765422261. Do not launch another run. portable BearSSL AES CBC and legacy one-block ECB wired directly into SWEET corecrypto_aes.c. Genuine bitslice implementation, no CPU AES/SIMD requirement, heap or fake global crypto table. Source fetched by `0020-stage-bearssl.sh` from official BearSSL git at immutable `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f`; MIT license retained, downloaded source stays out of git. Kernel limits include adapter only. All128/192/256-bit keys, CBC encrypt/decrypt, copied contexts, in-place/out-of-place; zero block count and size overflow handled, invalid keys clear context. Seven TUs compile to arm64 objects (`research/aes-objs`), imports resolve, all20 patches apply and sources match (`research/patch0020-check.log`). Sandbox `research/bt23/xnu`, originals `research/pre0020`. NEXT: Actions then actual-kernel NIST/random CBC/ECB checks and >=45s QEMU before another phone boot. Next artifacts out-0020 / bt24 / run24.log. 0020 updated CI pending. Local sources/checks match the scalar-only patch.
- **Latest built kernel0019**, implementation `256d3f0`, patches0001-0019. Actions `38763072907` PASSED (4m5s): https://github.com/dipa-studio/ios-sweet/actions/runs/38763072907. Kernel `xnu/out-0019/kernel.development.sweet`, SHA256 `a27df7568f03fb541cf0e8024c0a594fa178a85054fcf9eba29158cbd4c5ecc0`; checksum verified. Log/source `research/run23.log` / `research/bt23` (no nested .git). Seven pthread source/build/header files and staged adaptations byte-match local compile inputs.
- **0019 hardware photo received** `IMG_20261015_175306.jpg`: pthread registration visible, passes mbinit and DLIL checksum/scheduling, same AES fault as QEMU: PC`0xfffffe00079174e0` (`aes_encrypt_key128`), LR`0xfffffe000767c3a4` (`tcp_init`), FAR0x78, x8=0. Disassembly proves NULL g_crypto_funcs->ccaes_cbc_encrypt. Photo processed; no more0019 observation pending. General crypto table remains absent, other hash/mode operations may still fault after0020. DO NOT bypass TCP or install fake crypto. XNU already contains SHA256/HMAC implementations; AES source there is a dispatch wrapper. Full future provider interface libkern/libkern/crypto/register_crypto.h. Apple/corecrypto default README describes evaluation-only licensing, so no external corecrypto was fetched or staged; BearSSL selected for this portable AES integration.
- **0019 pthread FIXED in QEMU and observed beyond its init on phone**: 45s QEMU `research/q0019`, zero unknown glyphs, then AES panic. Actual-kernel API checks PASS `research/check-pthread19.gdb` / `.log`, guest `research/q0019-api`: function/callback table identity, actual provider pthread_init returns, locks/global hash/threadcall/typed zones initialized, thread_selfid via syscall shim + buffer bounds, process hash init/delete via shims restores NULL. Monitor quit prints expected remote-disconnect after PASS. All fixture guests stopped.
- **0019 provider**: genuine Apple libpthread-514.100.2 commit `a6c70ca0e544347a0377babf748f831577ec24f9`, exact paired release with xnu8796.141.3 in distribution-macOS/macos-135/release.json (`research/macos-135-release.json`). 0019 shell stage runs before patches (workflow copies *.sh); three SWEET wrapper TUs use kext BSD header view, vm_fault_external, renamed provider-side pthread_kern/current_uthread; register real function table at EARLY_BOOT SECOND, real pthread_init later. Stager applies bounded address casts, zero user addresses, proper panic format. SWEET opaque ksyn storage enlarged48->56 for trailing kwe_uth, checked with provider static assertion. Local pre-CI TargetConditionals fixture was syntax-only; artifact bt23 carries actual SDK header and CI is authoritative.
- **Phone0019 temporarily booted** 2026-10-15 15:51:36 UTC: exactly one FASTBOOT/product sweet verified; send OKAY0.406s, boot OKAY0.134s, total0.546s, exit0 (`research/boot0019.log`). Image `shim/out/shim-boot-0019.img`, 16,457,728 bytes, SHA256 `19429a57e486b856880df9e27327ed488e0139345311fdb0350974e72103a9a1`. Phone ADT/payload `shim/out/sweet-0019.adt` / `payload-0019.bin` timer19, unpacked ramdisk byte-match (`check-0019`). EntryPA0xb146b488, kernelendPA0xb2000000, boot_argsPA0xb2004000/top0xb2008000. Last user FASTBOOT+USB reply preceded this boot; do not assume phone is still in FASTBOOT.
- **CPU0018 physically verified** by `IMG_20261015_173951 (2).jpg`: boot CPU0 registered, real SGI1 verified, initialization complete -> BSD/MAC/mbinit -> old pthread-table panic. SweetCPU uses legacy IOCPU, ml_processor_register/processor_start/initCPU, real SGI1 clears SIGPdisabled before max CPUs completion; no forced flags/skipped waits. CPU APIs and two-CPU rejection passed (`research/check-cpu18.gdb`, `q0018-api`, `q0018-smp`). Single core; SMP/suspend unsupported. CURRENT SWEET has NO USE_APPLEARMSMP.
- QEMU next run: generate fresh `tools/mkadt.py research/q0020.adt --qemu` (timer27), mkpayload with `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress`, then `tools/qemu-sweet.py PAYLOAD OUT --secs 45 --kernel KERNEL --fail-on-panic`. 12s can miss later panics because IORTC waits30s. Runner snapshot only: panic exit2, blank/incomplete exit3; absence of panic does not mean complete boot. Qualcomm XPU/ABL/panel and phone SMC PSCI require hardware checks.
- Local checker `tools/xnu-cc.py research/run23.log research/bt23 FILTER --per-file`, XNU_CC_OBJDIR for objects. For new BearSSL TUs add XNU_CC_EXTRA with -I bt23/xnu/libkern/crypto/sweet_bearssl/{inc,src}. Patch checker `research/check-patch-order.py` uses temporary upstream index; source fixtures/artifacts ignored under research. GDB mask registers to unsigned64, use function-entry manual-call return traps, discard manipulated guests. No QEMU guest intentionally left running.

## Session log and earlier handoffs (superseded by the active summary above)

### Prior 0019 transition notes (superseded)

- Goal: iOS 16 generation XNU on sweet. Always commit completed work, use gh/Actions for kernel builds, keep this handoff current. Temporary fastboot boot only; preserve Android/backups.
- **0019 build PASSED** Actions `38763072907` (4m5s), implementation `256d3f0`. Kernel `xnu/out-0019/kernel.development.sweet`, SHA256 `a27df7568f03fb541cf0e8024c0a594fa178a85054fcf9eba29158cbd4c5ecc0`; checksum verified. Log/source `research/run23.log` / `research/bt23`; all seven patched files and staged provider adaptations match local compile inputs. Prefer bt23 as the next baseline.
- **0019 pthread FIXED in QEMU**: 45s run `research/q0019` registers provider, passes mbinit, DLIL SUM16 checks and DLIL thread scheduling. Actual-kernel GDB checks `research/check-pthread19.gdb` / `.log` PASS: function/callback table identity, real _pthread_init returns, locks/global hash/cleanup threadcall/typed zones non-NULL, thread_selfid via actual syscall shim with output bounds, process hash init/delete through actual shims restores NULL. Guest stopped after tests; no fixture left running. GDB monitor quit prints expected remote disconnect after PASS.
- **Current next blocker:** QEMU0019 panic data abort FAR0x78 at `aes_encrypt_key128` PC`0xfffffe00079174e0`, called by `tcp_init` LR`0xfffffe000767c3a4`. Disassembly confirms `g_crypto_funcs == NULL`, loading ccaes_cbc_encrypt at+0x78. General crypto registration is still absent; DO NOT bypass TCP or supply fake crypto. Next integrate a genuine compatible crypto implementation/provider (AES first needed here, other digest/mode APIs also used). XNU contains SHA256/HMAC but no AES implementation; its corecrypto_aes.c is a dispatch wrapper. Full crypto table is in libkern/libkern/crypto/register_crypto.h.
- **0019 phone image prepared and verified**, user reports FASTBOOT+USB again; exactly one device/product sweet verified. `shim/out/shim-boot-0019.img`, 16,457,728 bytes, SHA256 `19429a57e486b856880df9e27327ed488e0139345311fdb0350974e72103a9a1`; unpacked ramdisk matches phone payload (`shim/out/check-0019`, `payload-0019.bin`, `sweet-0019.adt`, timer19). EntryPA0xb146b488; kernelendPA0xb2000000; boot_argsPA0xb2004000/top0xb2008000. Usual debug cmdline cpus=1/-noprogress. **Temporarily booted 2026-10-15 15:51:36 UTC**: send OKAY0.406s, boot OKAY0.134s, total0.546s, exit0 (`research/boot0019.log`). User asked for photo after45s. Await the photo; DO NOT reboot again before observation. Bootloader acceptance only; no0019 physical progress observed yet.
- **Hardware photo confirms 0018 progress** (`IMG_20261015_173951 (2).jpg`): real phone prints `SWEET CPU: boot CPU 0 registered, SGI1 verified, initialization complete`, enters BSD/MAC, reaches `mbinit: done`, then the same missing-pthread-function-table panic as QEMU at pthread_shims.c:318. CPU completion/interrupt delivery is now physically observed. The photo was received; no further phone boot performed yet.
- **Patch0019 committed/pushed `256d3f0`; Actions `38763072907` queued/running:** https://github.com/dipa-studio/ios-sweet/actions/runs/38763072907. Do not launch a duplicate. genuine Apple OSS libpthread-514.100.2 provider (immutable commit `a6c70ca0e544347a0377babf748f831577ec24f9`), paired with xnu-8796.141.3 by Apple's `distribution-macOS/macos-135/release.json` (`research/macos-135-release.json`). `0019-stage-libpthread.sh` fetches/stages it before patches; workflow now copies shell scripts too. SWEET-only wrappers compile all three real kernel sources, rename provider-side symbols, use kext header view and vm_fault_external, register the real function table at EARLY_BOOT SECOND. Existing pthread_init then runs the actual provider initialization. No pthread wait/syscall is bypassed. Source staging includes bounded explicit address casts/zero user addresses and panic-format fixes. SWEET kernel opaque ksyn storage enlarged from48 to56 bytes to contain this provider's trailing kwe_uth, with a provider size assertion. Local compile of three provider TUs plus pthread_shims/kern_fork passed; imports resolve and provider exports do not collide with existing kernel symbols. All19 patches apply and changed sources match (`research/patch0019-check.log`). Source sandbox `research/bt22/xnu`, originals `research/pre0019`, objects `research/pthread-objs`. Local TargetConditionals fixture only has target macros for syntax; CI stages the real macOS SDK header and is authoritative. Next Actions artifacts: out-0019 / bt23 / run23.log; run QEMU >=45 seconds. 0019 CI is pending; no 0019 QEMU run yet.
- **Latest kernel implementation `e7d9550`, patches0001-0018; CI `38760004398` PASSED (3m56s)**: https://github.com/dipa-studio/ios-sweet/actions/runs/38760004398. No build is pending. Kernel `xnu/out-0018/kernel.development.sweet`, SHA256 `b3c8d59acc88f93a2c836eb2527a05ed4fbaac7c580a2ea8c3b795137f4aadf1`; checksum verified. Source/log `research/bt22` / `research/run22.log` (baseline for patch0019; no nested .git). New driver/config sources match CI exactly.
- **CPU wait FIXED in QEMU**: SweetCPU uses legacy IOCPU, validates single boot CPU, ml_processor_register -> processor_start -> initCPU real SGI1 -> scheduler/IOKit completion -> ml_set_max_cpus. It does NOT force a flag or skip a wait. CPU APIs passed: Running CPU0, processor_array[0] association, SGI signalling enabled, name, unsupported secondary-start error (`research/check-cpu18.gdb` / `.log`, `research/q0018-api`). Single-core only; SMP and suspend unsupported. Two-CPU topology fails explicitly (`research/q0018-smp`).
- **Next blocker reproduced in 45s QEMU** (`research/q0018-long`, zero unknown glyphs): BSD initialization reaches MAC framework, network mcache and `mbinit: done`, then **`pthread kernel extension not loaded (function table is NULL). @pthread_shims.c:318`**. Do not bypass pthread_init: find/integrate the matching open-source libpthread kernel implementation and register its real function table. A 12s run `research/q0018` looked panic-free before the 30s IORTC wait elapsed; use >=45s or GDB checkpoints for the next iteration. No userland/root filesystem boot yet.
- **Phone 0018 TEMPORARILY BOOTED** 2026-10-15 **15:31:15 UTC**: exactly one FASTBOOT device verified product sweet; send OKAY0.400s, boot OKAY0.134s, total0.539s, exit0. Local log `research/boot0018.log`. This confirms bootloader acceptance only. User was asked for a photo; await it, DO NOT reboot the phone again before their observation. No flashing performed.
- Current hardware image `shim/out/shim-boot-0018.img`, **16,437,248 bytes**, SHA256 **`b7a23595d143a76c72c9fe2cfcc5d77a8f16987b5af1a2703bbffdfa6922908c`**. Phone ADT/payload `shim/out/sweet-0018.adt` / `shim/out/payload-0018.bin` (timer19), unpacked ramdisk exactly matches payload (`shim/out/check-0018`). EntryPA0xb146b488; kernelendPA0xb1ffc000; boot_argsPA0xb2000000/top0xb2004000. Command line `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress`.
- QEMU payload/ADT `research/q0018.bin` / `research/q0018.adt` (timer27). Run `python3 tools/qemu-sweet.py research/q0018.bin research/NEW-OUT --secs 45 --kernel xnu/out-0018/kernel.development.sweet --fail-on-panic`; fresh ADT seed for a new payload. Output fb.png/fb.txt/regs.txt/qemu.log/result.json. Visible panic exit2; blank/incomplete decode exit3; no_panic_observed is snapshot-only, not successful boot. -noprogress prevents the graphical indicator corrupting console text. Qualcomm XPU/bootloader/panel and SMC PSCI still need physical validation.
- Patches0014-0017 fixed PRNG registration/direct SHA256, explicit unavailable trust-cache service with rejected loads/no matches, built-in SweetPlatformExpert, and timer PPI from ADT (phone19/default19, QEMU27). All their checks/artifacts are preserved in the history below. CURRENT SWEET has NO USE_APPLEARMSMP; do not assume gCPUIC/gAIC/gPMGR AppleARMSMP globals exist.
- Local single-file checker: tools/xnu-cc.py research/run22.log research/bt22 FILTER --per-file, output via XNU_CC_OBJDIR. Patch checker `research/check-patch-order.py` applies all18 via temporary index, matches sandbox sources. Sandbox for0018 `research/bt21/xnu`, originals `research/pre0018`, objects `research/cpu-objs`. First compiler issues were missing machine/atomic.h and nonexistent getNameSymbol; fixed and both TUs compiled successfully before CI. Fixtures/artifacts under research are local-only/ignored.
- GDB: mask int(register)&((1<<64)-1) for unsigned kernel pointers; use function-entry manual-call return traps, discard manipulated guests. No QEMU fixture is intentionally left running.

### Earlier active handoff snapshot (superseded)


- **0018 milestone:** Actions `38760004398` PASSED (3m56s), checksums passed, new CPU/build files byte-match CI tree. Kernel `xnu/out-0018/kernel.development.sweet`, SHA256 `b3c8d59acc88f93a2c836eb2527a05ed4fbaac7c580a2ea8c3b795137f4aadf1`; log/tree `research/run22.log` / `research/bt22`. QEMU `research/q0018` 12s: boot CPU registered, SGI1 verified, CPU initialization complete, **BSD initialization entered** (copyright, MAC framework, buffer headers), no panic/zero unknown glyphs. Direct CPU API checks PASS (`research/check-cpu18.gdb`, `.log`, `research/q0018-api`): CPU0 Running, processor matches processor_array[0], real SGI enabled, CPU name correct, secondary-start returns KERN_NOT_SUPPORTED. Two-CPU ADT correctly panics before registration (`research/q0018-smp`). Longer 45s run `research/q0018-long` still running; next BSD wait/fault not yet identified.
- **Prepared 0018 phone image:** `shim/out/shim-boot-0018.img`, 16,437,248 bytes, SHA256 `b7a23595d143a76c72c9fe2cfcc5d77a8f16987b5af1a2703bbffdfa6922908c`. Phone ADT/payload `shim/out/sweet-0018.adt` / `shim/out/payload-0018.bin`, usual debug args with cpus=1 and -noprogress. Unpacked ramdisk byte-compared (`shim/out/check-0018`). Entry PA remains 0xb146b488; kernel end PA 0xb1ffc000, boot_args 0xb2000000/top0xb2004000. User reports FASTBOOT+USB ready; read-only check found exactly one product sweet. NEXT: temporary fastboot boot of this verified image, record send/boot results, then await hardware photo without rebooting again.
- Patch 0018 committed/pushed **`e7d9550`**; Actions **`38760004398`** queued/running: https://github.com/dipa-studio/ios-sweet/actions/runs/38760004398. Do not launch a duplicate run.
- Active continuation: patch **0018** implemented in `iokit/Kernel/arm/SweetCPU.cpp` + arm64 source list + exact qcom,kryo470 personality. Keeps legacy IOCPU, accepts ONLY the single boot CPU, fills ml_processor_info from parsed topology with CPU object as cpu_id, calls ml_processor_register and processor_start. initCPU sends SGI1 via ICC_SGI1R_EL1 and waits (1-second deadline) for real cpu_signal_handler to clear SIGPdisabled. Only after successful startup calls ml_cpu_init_completed/cpusRunning and publishes completion/max CPUs. Secondary startup/suspend are explicitly unsupported. Local C++ compile passed for both TUs (`research/cpu-objs`), all imports resolve, object contains dsb ishst / ICC_SGI1R / isb; all18 patches apply in order and match sources. Sandbox `research/bt21/xnu`, originals `research/pre0018`; next CI artifacts should use `xnu/out-0018`, `research/bt22`, `research/run22.log`. User has the phone available; first run QEMU, then prepare/temporarily boot useful hardware progress.
- Goal: iOS 16 generation XNU on Redmi Note 10 Pro / sweet. User wants persistent progress, commits, kernel builds via `gh` Actions, and this handoff kept current across agent switches. Temporary `fastboot boot` only; preserve Android and backups.
- Latest kernel implementation: **`aa3f991`**, patches **0001-0017**. All four new Actions builds PASSED: 0014 `38748543058` (4m0s), 0015 `38749549779` (4m3s), 0016 `38750733996` (4m3s), 0017 **`38751507437` (4m7s)**. Latest: https://github.com/dipa-studio/ios-sweet/actions/runs/38751507437. No build is pending.
- **Current blocker: CPU initialization has no SWEET CPU driver.** QEMU registers SweetPlatformExpert, then kernel_bootstrap_thread waits in **kperf_init_early -> ml_wait_max_cpus**. Confirmed via actual-kernel GDB call stack (`research/locate-cpu-wait2.log` / `.symbols`) and normal-run `max_cpus_initialized == 2` (MAX_CPUS_WAIT). Do not force the flag or remove the wait. Next implement real CPU registration and completion using XNU's CPU/processor interfaces. CURRENT SWEET uses legacy IOCPU (`USE_APPLEARMSMP` is absent); enabling AppleARMSMP is a separate architectural change requiring GIC/PMGR services. No userland/root filesystem boot yet.
- Fixed this session: PC=0 unregistered PRNG callback (0014, built-in HMAC-SHA256 provider + direct entropy/write_random hashing); absent Image4/AMFI trust-cache service (0015, unavailable runtime, loads rejected and queries no-match); missing platform driver (0016, SweetPlatformExpert exact personality); incorrect QEMU timer IRQ (0017, validated ADT PPI property, phone default19/QEMU27).
- **Latest kernel** `xnu/out-0017/kernel.development.sweet`, SHA256 `055a80190ab998b4df9203f1102072dcc78faad1779a537a514e522b682b582f`. Buildtree/log **`research/bt21` / `research/run21.log`**; all nine changed C/C++/header/config files byte-match local checked sources. Checksums passed. Entry PA `0xb146b488`, kernel end PA `0xb1ff4000`. Preferred baseline for patch 0018: `research/bt21/xnu` (no nested .git).
- **QEMU verified**: `research/q0017-noprogress` ran **30 seconds**, no visible panic, **zero unknown glyphs**, IRQ exceptions returned normally (4 IRQs, tickless idle). It still waits for CPU completion, so this is NOT a completed boot. Earlier 15s run `research/q0017` captured 122 IRQs, timer value27, GICR_ISENABLER0 `0x08000002`, and CPU WAIT; graphical progress overlay corrupted 13 glyphs. Add **`-noprogress`** to keep the console readable. New runner classifies incomplete/blank decoding explicitly (exit3 with --fail-on-panic), visible panic exits2. Snapshot-only; use regs/GDB to diagnose stalls.
- Current QEMU payload/ADT: **`research/q0017-noprogress.bin` / `research/q0017.adt`**. Run: `python3 tools/qemu-sweet.py research/q0017-noprogress.bin research/NEW-OUT --secs 30 --kernel xnu/out-0017/kernel.development.sweet --fail-on-panic`. Generate fresh seed with mkadt for a new payload. QEMU virt models generic ARM execution, not Qualcomm XPU/bootloader/panel or the phone's SMC PSCI conduit.
- **Prepared phone image**: **`shim/out/shim-boot-0017.img`**, 16,416,768 bytes, SHA256 `51ff7fe30b4a6668c3452ffe1da922c5ac30cb8de60625c2a652587ecbd0ec92`. Phone ADT/payload `shim/out/sweet-0017.adt` / `shim/out/payload-0017.bin` (timer19). Unpacked ramdisk exactly matches payload (`shim/out/check-0017`). Command line **`debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam -noprogress`**. NOT sent to phone this session: known CPU-driver wait should be addressed in QEMU first. Last actual phone boot remains 0013; user's latest photo `IMG_20261015_160033.jpg` confirmed the old PRNG PC=0 panic.
- Direct QEMU/GDB API checks: PRNG 600-byte chunking, buffer bounds, changing output, zero-length reads/writes, user reseed, contended refresh, generator1 init/output PASS again on latest0017 (`research/check-prng17.gdb` / `.log`, guest `research/q0017-api`). Trust-cache unavailable-service/argument/output cases PASS on0015 (`research/check-trustcache.gdb` / `.log`). Platform registration + target/product normal/truncated/zero/null/bounds PASS on0016 (`research/check-platform.gdb`, `research/check-platform3.log`). Different platform ID correctly retains IOPanicPlatform fallback (`research/q0016-negative`). Timer PPI32 and size2 correctly panic (`research/q0017-badppi`, `research/q0017-badsize`); omitted property selects19 (`research/q0017-default`). These are API/bring-up checks, not crypto certification or SMP scheduling validation.
- Local checker **`research/check-patch-order.py`** verifies all17 patches and changed source equality using a temporary upstream git index. Fixtures/logs/artifacts under research are local-only and ignored. For GDB unsigned kernel pointers, mask `int(register_value) & ((1<<64)-1)`; x30/x29 may be rendered signed. Stop at a function entry for manual-call return traps, and discard each manipulated guest after API tests. All fixture QEMU guests have been stopped.


- User wants persistent progress toward iOS 16, commits for completed changes, builds through `gh` / GitHub Actions.
- Keep this file current at every milestone so another agent can resume immediately, including when usage limits interrupt a session.
- Patch 0017 committed/pushed `aa3f991`, Actions `38751507437` running: https://github.com/dipa-studio/ios-sweet/actions/runs/38751507437. Next artifacts: xnu/out-0017, research/bt21, research/run21.log. Do not duplicate.
- Patch 0016 kernel downloaded/checksum verified: SHA256 `d06336c54baa06e0df6561a8bd7df98a9b9f7502c9381c62d1a44c045cd1ce46`, `xnu/out-0016/kernel.development.sweet`; buildtree/log `research/bt20` / `research/run20.log`. QEMU `research/q0016` (10s) prints platform expert registered, zero unknown glyphs, no panic observed BUT stalls (timer mapping still wrong until 0017). Direct actual-kernel GDB tests passed for registered instance and target/product names, including maxLength=1/0 and NULL, sentinels intact (`research/check-platform.gdb`, `research/check-platform3.log`, `research/q0016-api3`). First two fixture attempts used premature/wrong return breakpoints; discarded, corrected fixture uses start-return observation then a function-entry return trap. No phone boot yet.
- Patch 0016 CI `38750733996` PASSED (4m3s); artifacts not yet downloaded/booted. Patch 0017 prepared to fix QEMU timer fidelity BEFORE interpreting future no-panic/stall runs: actual `qemu-system-aarch64 -M virt,gic-version=3,dumpdtb=research/qemu-virt.dtb ...` timer property has virtual PPI 11 => INTID 27, while phone uses INTID 19. Kernel formerly hardcoded 19. New optional /arm-io/gic virtual-timer-intid property selects the PPI (validate exact u32 and 16..31); missing property retains phone default 19. One RO-late global drives GIC enable and sleh_irq dispatch. tools/mkadt.py emits phone19/QEMU27. Both C TUs compile (`research/timer-objs`), ADT serialize/parse checks confirm values/addresses, all 17 patches apply and match. Sandbox `research/bt19/xnu`, originals `research/pre0017`; initial local sleh compile failed due read-only exported header not updated, fixed export and BOTH recompiled successfully. CI exports normally.
- Architecture correction for next agent: CURRENT SWEET board_config does NOT define USE_APPLEARMSMP; it compiles the legacy IOCPU path, not cpu_boot_thread/IOPMGR AppleARMSMP. Existing roadmap mentions AppleARMSMP as a future approach. Do not look for gCPUIC/gAIC/gPMGR globals in the current kernel: they are absent. Determine the actual CPU-init wait after platform registration before choosing the next driver architecture.
- Patch 0016 committed/pushed as `0dcdf5c`; Actions `38750733996` running: https://github.com/dipa-studio/ios-sweet/actions/runs/38750733996. Next artifacts: `xnu/out-0016`, `research/bt20`, `research/run20.log`.
- Patch 0016 implemented: new `iokit/Kernel/arm/SweetPlatformExpert.cpp`, arm64 source list, built-in personality in KernelConfigTables.cpp guarded by ARM64_BOARD_CONFIG_SWEET. Matches only xiaomi,sweet at score 10000, keeps IOPanicPlatform fallback for other hardware. Uses IODTPlatformExpert base initialization/power domain and createNubs CPU logical-ID annotation; overrides top-level publishing because base requires nonexistent Apple NVRAM /options. Publishes real CPU/top-level nodes, provides bounded target/product names, and registers the platform service. GIC/PMGR and arm-io child-bus drivers remain separate work. Both C++ TUs compile (`research/platform-objs`), all imports resolve against 0015/own objects, all 16 patches apply and sources match. Sandbox `research/bt19/xnu`; originals `research/pre0016`. NEXT: full Actions/QEMU; inspect CPU boot waits after the platform registers, do not equate absence of panic with successful boot.
- Patch 0015 CI `38749549779` PASSED (4m3s), checksum verified. Kernel `xnu/out-0015/kernel.development.sweet`, SHA256 `ca1b424a596c7058550ad1659080a333e7643270f019656401d80bf2b876645f`; buildtree/log `research/bt19` / `research/run19.log`. QEMU `research/q0015` (10s, zero unknown glyphs) passes trust-cache handling and machine lockdown, then panics `Unable to find driver for this platform: "xiaomi,sweet" @IOPlatformExpert.cpp:2319` (IOPanicPlatform fallback). Next concrete work: add a built-in SWEET IODTPlatformExpert personality/class; keep the fallback for mismatched platforms. No phone boot yet.
- Direct trust-cache API checks PASSED in the actual 0015 kernel under QEMU/GDB (`research/check-trustcache.gdb`, `research/check-trustcache.log`, `research/q0015-api`): runtime pointers NULL, hash/UUID queries return NOT_FOUND, typed/untyped/legacy loads return NOT_SUPPORTED, capabilities outputs zero and bounds preserved, invalid-argument cases still reject. Second PRNG check also verifies contended refresh returns immediately (`research/check-prng2.log`, `research/q0014-api2`).
- Patch 0015 committed/pushed `8f851d4`, Actions run `38749549779` running: https://github.com/dipa-studio/ios-sweet/actions/runs/38749549779. Do not duplicate.
- Direct PRNG API checks passed in the REAL 0014 kernel under QEMU/GDB, stopped before trust-cache init (`research/check-prng.gdb`, log `research/check-prng.log`, guest `research/q0014-api`). Invoked read_random for 600 bytes (chunking and buffer sentinel intact), repeated output differed, zero-length read/write succeeded, write_random(64-byte input) succeeded, secondary generator 1 initialized and generated distinct output. QEMU log has no exceptions during these checks; guest was discarded after the tests. This tests API behavior, not a cryptographic certification or SMP scheduling.
- Patch 0015 implemented in `bsd/kern/kern_trustcache.c`: SWEET with missing Image4/AMFI marks both runtime pointers NULL and logs service unavailability. Existing static loader handles NULL. Public load APIs return KERN_NOT_SUPPORTED; hash/UUID queries return KERN_NOT_FOUND; capabilities outputs are zero with KERN_NOT_SUPPORTED. Invalid-input checks remain, and Apple paths/available-provider initialization retain existing behavior. No trust is granted. Local arm64 compile passed (`research/trustcache-objs`), all 15 patches apply and sources match. Sandbox `research/bt18/xnu`, baseline `research/pre0015`. Next: Actions/QEMU and direct unavailable-service API checks using GDB.
- Patch 0014 CI `38748543058` PASSED (4m0s), artifact checksum passed. Kernel `xnu/out-0014/kernel.development.sweet`, SHA256 `741de20c851755d333759d7e668346f3edb4f325efac4cc7c142d80d1f5ff75c`; buildtree/log `research/bt18` / `research/run18.log`. QEMU run `research/q0014` (10s, zero unknown glyphs) prints `SWEET PRNG: HMAC-SHA256 registered`, passes commpage initialization, loads vnguard policy, THEN panics `image4 interface not available @kern_trustcache.c:253`. PC=0 fault FIXED IN QEMU. No new phone boot performed.
- Next work: SWEET currently has neither AppleImage4 nor AMFI. `trust_cache_runtime_init` unconditionally requires both; unlike BCM2837, SWEET enters this startup path. Investigate an explicitly unavailable trust-cache runtime with rejected loads/no query matches while providers are absent; preserve all Apple-platform checks. Merely skipping the startup call would leave later AMFI/IMG4 dereferences unsafe. Existing load_static_trust_cache already handles trust_cache_rt == NULL.
- QEMU runner now supports `--kernel MATCHING_KERNEL --fail-on-panic`: runtime font extraction from the payload produces exact `fb.txt`, plus `result.json`; a visible panic returns 2. Baseline 0013 re-run `research/q0013-text` detects the same NULL callback panic with zero unknown glyphs. Synthetic glyph roundtrip (including literal `?`) and invalid-VA rejection passed. Screen rows remain circular, not a full log; `no_panic_observed` does not prove successful boot. README has the invocation.
- Patch 0014 committed/pushed as `be61f99`; Actions run `38748543058` is running: https://github.com/dipa-studio/ios-sweet/actions/runs/38748543058. Do not start a duplicate build.
- 2026-10-15 active: hardware photo `IMG_20261015_160033.jpg` confirms the same PC=0 instruction-fetch abort as QEMU (LR `0xfffffe0007443fe4` = read_random). Independently reproduced with kernel 0013 in `research/q0013` (8-second run); prior allocator fix works. Latest tooling commit reviewed: `8d66d2d`.
- Patch 0014 implemented: registers a built-in HMAC-SHA256 DRBG provider at EARLY_BOOT/FIRST, before commpage creation. A shared mutex serializes output/reseed across CPUs (correctness first; no per-CPU scaling yet), initgen validates CPU identities, refresh uses try-lock and the existing entropy filter/health tests. SWEET entropy accumulation and write_random now use the built-in SHA256 directly; no incomplete g_crypto_funcs table is registered. The existing bootloader-seed requirement remains enforced.
- Local validation: both PRNG translation units compile to arm64 objects in `research/prng-objs`; no SHA256 wrapper imports remain. All 14 patches apply in CI order and resulting PRNG sources match local inputs. Sandbox `research/bt17/xnu`, originals `research/pre0014`, checker `research/check-patch-order.py`. NEXT: Actions kernel build, download to `xnu/out-0014`, run the QEMU payload before requesting another phone boot. Baseline QEMU ADT/payload are `research/q0013.adt` / `research/q0013.bin`.
- 2026-10-15 08:15 QEMU EMULATION WORKS (`tools/qemu-sweet.py`, see "QEMU emulation" below). Patch 0013 VERIFIED in QEMU: boot passes kmem_crypto_init and ulock_initialize. NEXT BLOCKER (reproduced in QEMU, expected on hardware too): `pmap_create_commpages -> random() -> RandomULong -> read_random -> prng_funcs.refresh == NULL` (instruction fetch abort at pc 0, lr read_random+0x34). Nobody calls `register_and_init_prng` (closed corecrypto kext does it on Apple). Fix = patch 0014: SWEET-registered cckprng_funcs provider (osfmk/prng/prng_random.c); note random_cpu_init also panics while !prng_ready. The 07:26 hardware boot of 0013 will most likely show this same panic.
- Previous hardware boot: patch 0013 (`a3a46e2`) CI `38686345689` PASSED (3m44s), image `shim/out/shim-boot-0013.img` was temporarily booted on 2026-10-15 at 05:26 UTC: send OKAY (0.407s), boot OKAY (0.134s), total 0.546s. Superseded by the hardware/QEMU PC=0 observation and patch 0014 work above.
- Latest kernel implementation commit: `8f851d4`. Latest successful kernel CI: `38749549779` (patch 0015), https://github.com/dipa-studio/ios-sweet/actions/runs/38749549779.
- CURRENT image: `shim/out/shim-boot-0013.img`, 16,412,672 bytes, SHA256 `110d1c46aee4b60253db24b6535e9781c4cf0fd25ca2a70e9016cf81378cea25`. Kernel `xnu/out-0013/kernel.development.sweet`, SHA256 `f0b1d375995316c550ce7014ff234d8271e9b9ac2857795ceff41b76ba2cd740`, plain arm64. CI log confirms 0013 applied; checksums passed. Entry PA `0xb146b488`, kernel end PA `0xb1ff4000`.
- Current log/buildtree: `research/run17.log`, `research/bt17` (extracted, no nested .git; preferred baseline for patch 0014). Payload/ADT: `shim/out/payload-0013.bin`, `shim/out/sweet-0013.adt` (includes /defaults). Unpacked ramdisk byte-compared with payload in `shim/out/check-0013`.
- Patch-0012 original image: `shim/out/shim-boot-0012.img`, 16,412,672 bytes, SHA256 `cf4b8ec4a65a51888d71c17d09cd0831d6b761b90e2531fdb8e575c32f4fd24a`. Kernel `xnu/out-0012/kernel.development.sweet`, SHA256 `69b78f49f6459cc63a0af44e7cf73c1779ef72130ef72b12ae86c88183ffc742`; checksums passed and sweet_early_relocate symbol present. Entry PA remains `0xb146b488`, kernel end PA `0xb1ff4000`.
- Patch-0012 log/tree: `research/run16.log`, `research/bt16` (extracted, no nested .git; preferred baseline for next patch). CI log confirms 0012 applied. Payload `shim/out/payload-0012.bin`, ADT `shim/out/sweet-0012.adt`; packed ramdisk byte-compared with payload in `shim/out/check-0012`.
- Active payload command line: `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam`.
- Latest observed photo: `/home/dipa/Downloads/IMG_20261015_071346.jpg` (local only). Stages 9 (kernel framebuffer VA), 10 (TTBR0 off/TLB flush), 11 (physmap table pointers) and 12 (calling pmap_bootstrap) all visible. Persistent diagnostics are VERIFIED ON HARDWARE.
- pmap.c:1987 is the assert after SecureDTLookupEntry(NULL, "/defaults", &entry). The pmap-max-asids property itself is optional; an empty /defaults uses XNU's MAX_ASIDS. Do not bypass the assertion or guess an ASID limit.
- Previous payload-only fix image: `shim/out/shim-boot-0012-defaults.img`, SHA256 `3ff61a268853c6ea7cbf284833f1346a1d791980ca366b6e1a215a86e040512b` (16,412,672 bytes). Same kernel/CI as 0012; ADT 2516 bytes (`shim/out/sweet-0012-defaults.adt`), root /defaults present with no ASID override. Payload `shim/out/payload-0012-defaults.bin`; unpacked ramdisk exactly matches payload (`shim/out/check-0012-defaults`). This boot reached the allocator crypto NULL-pointer fault below.
- Latest hardware photo: `/home/dipa/Downloads/IMG_20261015_071608.jpg` (local only). Normal serial framebuffer console works. VM bootstrap/zone initialization, logging, scheduler, IPC, KDP and ulock_initialize print before the kmem_crypto_init data abort. gPanicBase warnings are expected because PLATFORM_PANIC_LOG_DISABLED is configured, and are not the faulting call.
- Faulting instruction: `ldr x0, [x8, #0x150]` in crypto_random_kmem_ctx_size; x8 = NULL g_crypto_funcs. Source: libkern/crypto/corecrypto_rand.c and osfmk/vm/vm_kern.c:2448. rand.h explicitly permits NON-cryptographic kmem RNGs, but requires no locking in generation and context size <=256. Do not substitute read_random here: the global PRNG provider is also unregistered and kmem generation must remain lock-free. early_random may seed contexts during single-CPU bootstrap; it uses the built-in HMAC-SHA256 DRBG with the host-generated ADT seed.
- Patch 0013 keeps the replacement entirely private to vm_kern.c: SplitMix64 state is 8 bytes per CPU/sizeclass, initialized using early_random. Uniform selection uses rejection sampling to avoid modulo bias. Other platforms retain the original corecrypto calls; SWEET's generic crypto APIs/registration remain untouched. Reference: https://prng.di.unimi.it/splitmix64.c (Sebastiano Vigna, public domain).
- Validation: vm_kern.c compiles to arm64 (`research/kmem-rng-objs`, using `research/run16.log` + `research/bt16`). Undefined symbols include early_random and NO crypto_random_* references. All 13 patches apply in CI order and match the checked source. Original saved as `research/vm_kern.pre0013.c`.
- RNG host checks: extracted actual new helper in `research/kmem-rng-check.c`; 16,384 outputs match the author's downloaded reference (`research/splitmix64-reference.c`), 147,456 bounded outputs satisfy their limits (including 1 and UINT64_MAX), and a forced rejection advances correctly. Full kernel crypto services and the registered kernel PRNG provider remain future work; this patch only supplies the allocator RNG contract.
- Patch-0011 artifacts: kernel `xnu/out-0011/kernel.development.sweet`, log `research/run15.log`, extracted buildtree `research/bt15` (no nested .git). CI log confirms patch 0011 applied; artifact checksums passed. Kernel is plain arm64, entry VA `0xfffffe000746b488` -> PA `0xb146b488`, kernel end PA still `0xb1ff4000`.
- Patch-0011 image: 16,412,672 bytes, SHA256 `29ad5cbfc752473de4af2c471a24a8b34f92da4bff5afec65c614b90cd3ad53a`. Kernel SHA256 `8ac3a956894b09f7bd0d890de8c5de38c65513287feb1e1bcd12db8ca772ee5c`. Payload/ADT in `shim/out/payload-0011.bin`, `shim/out/sweet-0011.adt`. Header unpacked/checked in `shim/out/check-0011`.
- First patch-0011 attempt timed out waiting for FASTBOOT; superseded by the successful send/boot recorded above. Do not repeat the boot before the user reports the current screen.
- Patch-0011 photo: `/home/dipa/Downloads/IMG_20261015_070218.jpg` (local only). Visible stages 1-8 and old red shim text; entry PA B146B488, boot args PA B1FF8000 / top B1FFC000. No evidence yet locating execution after stage 8.
- Patch-0012 sandbox: `research/bt15/xnu` (NO nested .git). Proposed permanent debug VA: VM_MIN_KERNEL_ADDRESS + ARM_TT_L2_SIZE, in the reserved gap below gVirtBase and above low globals; map the same PA framebuffer as Normal-NC in the final TTBR1 before arm_vm_physmap_init changes phystokv(). Keep the early panic sink until normal kprintf startup.
- Patch 0012 validation: all 4 changed C translation units compiled to arm64 objects in `research/post-ttbr0-objs`; internal header export added to osfmk/arm64/Makefile and recreated locally in EXPORT_HDRS for pe_serial.c. All 12 patches apply in CI order and match all 6 edited files. Baselines are saved under `research/pre0012/`.
- Actual mapping-helper host model (`research/early-map-check.c`, barrier stubbed only for host compilation) confirms: VA `0xfffffe0002000000`, L1 index 2016, L2 index 1; descriptor `0x006000009c000605` = framebuffer PA, Normal-NC, outer-shareable, EL1 RW, PXN+UXN. All other L2 entries preserved. The gap is excluded by ARM_LARGE_MEMORY's pmap_virtual_region(0).
- Next boot command line MUST add `-enable_kprintf_spam`: DEVELOPMENT disables kprintf_output by default even when DB_KPRT is set (`pexpert/arm/pe_kprintf.c`). Planned command line: `debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam`.

### Patch 0012 screen legend (after original stages 1-8)
- 9: kernel framebuffer VA live; 10: TTBR0 off / TLB flushed; 11: physmap pointers rebound.
- 12: calling pmap_bootstrap; 13: pmap_bootstrap returned; 14: early I/O page tables ready; 15: arm_vm_init returned.
- 16: calling serial_init; 17: fbcon config read / mapping; 18: fbcon mapping returned; 19: serial_init returned; 20: kprintf startup complete.
- Normal serial initialization clears the screen, so earlier stages may disappear before 19. If serial exists, early console disables after 20; otherwise early panic output stays enabled.
- Local source sandbox: `research/bt13/xnu` (git baseline `623b060`, patches 0001-0008 already in baseline; uncommitted export edits correspond to patch 0009). Preserve those edits when producing patch 0010.
- Previous compile log/tree: `research/run13.log`, `research/bt13`; previous kernel: `xnu/out/kernel.development.sweet`. New successful log/tree: `research/run14.log`, `research/bt14`; new kernel: `xnu/out-0010/kernel.development.sweet`.
- Current device access: patch-0012 image was temporarily started from FASTBOOT; no adb connection is expected. Never flash partitions for bring-up; use `fastboot boot` with the shim image.
- Patch `0010` lives in `xnu/patches/0010-sweet-early-framebuffer-debug.patch`. Its exact compiled sources are under `research/bt13/xnu`; generated objects are in `research/early-objs`.
- Local checks passed: all 5 changed/new translation units compiled to arm64 Mach-O objects; new console only imports `_doprnt` and `iso_font` (both exist in the previous kernel). All 10 patches applied to a temporary upstream git index in CI order, and all 7 resulting changed source files matched the local compile inputs.
- Reproduce changed-file compilation: `XNU_CC_OBJDIR="$PWD/research/early-objs" python3 tools/xnu-cc.py research/run13.log research/bt13 arm_init.c arm_vm_init.c kern/debug.c arm64/start.s osfmk/arm64/sweet_early.c --per-file` (create the output directory first). The helper now accepts explicit new source paths absent from the old artifact's Makefiles and rejects empty selections.
- Device command result: `adb reboot bootloader`, then `timeout 30s fastboot boot shim/out/shim-boot-0010.img`: send OKAY (16028 KB), boot OKAY, total 0.541s. This confirms bootloader acceptance only, not XNU progress.
- The successful boot above was on 2026-10-14. On 2026-10-15, `timeout 45s fastboot boot ...` timed out waiting for a device; no image was sent. Boot image SHA256 rechecked and unchanged. No new build is needed to repeat the trial.
- Earlier retry: `timeout 90s fastboot boot shim/out/shim-boot-0010.img` timed out (exit 124). This is superseded by the successful 2026-10-15 repeat boot recorded above; do not repeat it until the user reports the screen.
- User observation confirms MMU-on C entry, platform expert, CPU topology/bootstrap, startup bootstrap and cpu_init all complete. Failure is within arm_vm_physmap_init (non-XNU_MONITOR branch), before stage 8 / TTBR0 teardown. Old red shim text remains behind the early console; this is expected because only written rows are cleared.
- New edit/compile sandbox is `research/bt14/xnu` (extracted artifact, NO nested .git; `git diff` there would act on the parent project). Use a saved baseline file / generated unified diff, or explicitly initialize a local baseline before editing. `research/bt13/xnu` does have its own baseline git repo.
- Exact user-reported panic: `arm_vm_init.c:1606 Assertion failed: (temp_ptov_table[ptov_index - 1].va + temp_ptov_table[ptov_index - 1].len) <= physmap_end`.
- Root cause: MacOSX build sets `ARM_LARGE_MEMORY=1`; `XNU_MONITOR` is off. Block alignment in arm_vm_physmap_slide can add gaps, but the non-PPL large-memory physmap_end omitted the padding already present in the small-memory branch. Patch 0011 reserves PTOV_TABLE_SIZE*ARM_TT_TWIG_SIZE (8*32MB) in both the aperture bound and its L1 allocation; monitor/PPL builds retain zero padding. The assertion is preserved.
- Validation: `arm_vm_init.c` compiled to an arm64 object using `research/run14.log` + `research/bt14` (object in `research/physmap-objs`). All 11 patches apply in CI order and produce exactly that source. Host harness `research/physmap-check.c` extracts the real XNU slide function with page-table-write stubs: all 65,536 page-aligned slides within 1GB checked against the current kernel memory layout; old bound fails 65,504 cases, padded bound fails zero; worst overrun 0x1ffc000 bytes. Baseline source saved as `research/arm_vm_init.pre0011.c`.
- CI: https://github.com/dipa-studio/ios-sweet/actions/runs/38638702083 (success; artifacts and full log downloaded).
- New image: `shim/out/shim-boot-0010.img` (16,412,672 bytes, SHA256 `ed2c270e0081bad5ff517be415f9bfe8805463aea7866732203fa97ac737e64e`). Previous image preserved as `shim/out/shim-boot-pre0010.img`.
- New kernel SHA256: `3ee05270cc291c49589a101678f904b1b69cb2f2575e05398bce8a4e052f409a`. Artifact checksums passed; arm64 (not arm64e), early-console symbols present. Payload entry VA `0xfffffe000746a488` -> PA `0xb146a488`; kernel end PA `0xb1ff4000`. Command line remains `debug=0xc serial=3 cpus=1 keepsyms=1`.

### Patch 0010 screen legend
- Bottom-left white 64x32 tile: assembly entered `start_first_cpu`, before page tables/MMU.
- Text `SWEET EARLY 1`: entered `arm_init` with MMU on; 2: platform expert done; 3: CPU topology done; 4: CPU bootstrap done; 5: startup bootstrap done; 6: CPU init done; 7: entering `arm_vm_init`; 8: leaving bootstrap TTBR0.
- `SWEET EARLY PANIC:` prints a copy of panic arguments before normal panic handling needs per-CPU/thread state.
- In patches 0010/0011 the console disabled before TTBR0 invalidation; patch 0012 replaces that with a persistent kernel VA alias and diagnostics through normal serial/kprintf startup (see its legend above).
- Screen contents require a physical observation from the user: adb cannot capture a framebuffer after Android has been replaced by a bare-metal kernel.

## QEMU emulation (2026-10-15)
- `tools/mkadt.py OUT.adt --qemu` = same ADT with QEMU virt GICD 0x08000000 / GICR 0x080a0000 / CNTFRQ 62.5 MHz.
- `tools/qemu-sweet.py PAYLOAD OUTDIR [--secs N] [--hmp "x /8gx ADDR"] [--gdb]`: host-side copy of shim/loader.c
  (segments + ADT + boot_args at their PAs, 6-instruction stub sets x0 and jumps), `-M virt,gic-version=3 -cpu cortex-a76`
  (same ID_AA64MMFR0 as Kryo 470), 4G RAM so 0x9c000000 fb and 0xb0000000 kernel are plain RAM.
  Outputs `fb.png` (the screen), `regs.txt`, `qemu.log` (exceptions with ESR/FAR/ELR). `--gdb` halts with a stub on :1234
  (system `gdb` + `set architecture aarch64`, `hbreak *VA` works with the MMU on).
- Not emulated: Qualcomm XPUs, ABL, real panel, PSCI conduit (QEMU virt uses hvc). Hardware still decides those.
- Example: `python3 tools/mkadt.py /tmp/q.adt --qemu && python3 tools/mkpayload.py xnu/out-0013/kernel.development.sweet /tmp/q.adt /tmp/pq.bin --cmdline 'debug=0xc serial=3 cpus=1 keepsyms=1 -enable_kprintf_spam' && python3 tools/qemu-sweet.py /tmp/pq.bin /tmp/q`

## Layout
- `backup/`  partition dumps + full sdb..sdf LUNs, `SHA256SUMS` (all verified on-device == local)
- `dtb/`     live FDT (from OrangeFox), PixelOS boot.img dtb, dtbo, dts versions
- `shim/`    bare-metal boot shim (`./build.sh` -> `out/shim-boot.img`)
- `research/` mainline sm7150 dts, XNU pe_fiq.c etc, PocketDarwin patches
- `tools/unpack_bootv2.py`

## Device access
- No root in PixelOS 17 (user build, adb root disabled). Root = `fastboot boot recovery/recovery.img` (OrangeFox R12.0_2, temp boot, not flashed).
- `fastboot boot` works for stock boot.img, OrangeFox, and our shim.
- Shim resets itself via PSCI SYSTEM_RESET; IMEM restart_reason 0x77665500 is seen
  (bootreason=bootloader) but ABL still boots Android, so it does not stop in fastboot.

## Hardware facts (live DT + shim measurements)
- Framebuffer (ABL cont splash): 0x9c000000, 1080x2400, stride 4320, a8r8g8b8, panel is DSC *video* mode (no kick needed).
- RAM: 0x80000000+2G, 0x100000000+0xfcc00000. Live reserved-memory = PixelOS base dtb + sweet dtbo fixups.
- GICv3: GICD 0x17a00000, GICR 0x17a60000 (stride 0x20000, 8 PEs). GICD_TYPER 0x007B041D: SecurityExtn=1 (DS=0).
  ABL leaves GICD_CTLR = 0x10 (ARE_NS on, groups off). Writing 0x13 reads back 0x12: EnableGrp1A (bit1) is the one that matters.
- GIC Group 1 VERIFIED (shim 2c): vtimer INTID 19 = 30 IRQs/300ms, ptimer INTID 18 = 30, SGI 1 to self = 10/10.
  ICC_SRE=1 already, ICC_CTLR 0x8440, priority/enable writes stick. GICR_IGROUPR0 and GICD_IGROUPRn read 0 from NS
  even though Group 1 delivery works (RAZ in NS view) - do not use them as a health check.
  INTID 28 shows pending constantly (unknown PPI 12).
- Timer 19.2 MHz. Qualcomm PPI numbering: secure-phys/phys/virt/hyp = PPI 1/2/3/0 -> vtimer INTID 19, ptimer 18 (NOT 27/30).
- PSCI 1.1 via SMC, SMCCC 1.1. CPU_ON ok; SYSTEM_SUSPEND and SYSTEM_RESET2 unsupported.
- SMP: CPU_ON works for all 7 secondaries (MPIDR 0x81000n00).
- Entry EL1, MMU off, x0 = DTB (magic ok). ID_AA64MMFR0 = ...101122: 16K granule YES, 4K YES.
- No serial console: debug UART SE is in SPI mode on sweet. Screen is the only debug channel.

## XNU implications
- XNU GICv3 path (pexpert/arm/pe_fiq.c, VMAPPLE) puts the timer (PPI 27) in Group 0 = FIQ. With SecurityExtn=1,
  Group 0 is secure -> impossible from NS EL1. Need: Group 1 IRQ, ICC_IGRPEN1, INTID 19, and the timer handled in the IRQ path.
- XNU VMAPPLE PSCI uses `hvc`; sweet needs `smc`.
- PocketDarwin NonAppleGenericCpu.patch only swaps -mcpu=apple-h7 for -march=armv8-a.

## Milestone 3 (2026-10-14): 16K MMU verified
- ABL loads the Image at 0x80080000 (base 0x80000000 + 0x80000) regardless of text_offset=0.
- 16K granule, T0SZ=28 (L2 start, 32MB blocks), MAIR 0x44ff00, TCR 0x1409CB51C, PARange=2 (40-bit PA).
- Only own image pages WB (Qualcomm XPUs: never map carve-outs cacheable); fb Normal-NC; rest Device.
- AT S1E1R checks all as expected; unmapped -> translation fault L2.
- Fill fb: 110 ms (MMU off) -> 3.5 ms (NC). Memory loop 70 ms -> 0.7 ms. vtimer + SGI IRQs still fine with MMU on.

## XNU loader design notes (xnu-8796)
- Entry: `_start` -> `start_first_cpu`, x0 = boot_args (PA), MMU off, EL1. boot_args: Revision/Version 2,
  virtBase/physBase/memSize/topOfKernelData, Boot_Video (fb 0x9c000000, rowBytes 4320, 1080x2400, depth 32),
  deviceTreeP/Length (ADT), CommandLine[608], bootFlags, memSizeActual.
- start.s maps [kernel mach header .. physBase+memSize) with cacheable BLOCKS. On Qualcomm every XPU carve-out
  must therefore lie below the kernel: use physBase = 0xb0000000 (above ramdump_fb 0xaf000000+16M,
  cdsp_sec, qseecom), end before rmtfs 0xfde01000 -> memSize ~0x4d000000 for bring-up.
- Base ADT: iPhone 8 d20ap DeviceTree from iOS 16.7.16 IPSW (tools/remotezip.py + tools/adt.py; LZFSE payload).
  Template values are empty: the loader must fill chosen/*, memory-map, cpu*/reg etc. like iBoot.
- XNU build: GitHub Actions (dipa-studio/ios-sweet, xnu.yml) via blacktop/darwin-xnu-build, MACOS_VERSION=13.5.
  New-clang fixes in xnu/patches; Xcode 16 iig is incompatible (IORPC.kernelContent) -> macos-14 runner, oldest Xcode.

## Kernel architecture plan (SWEET machine config)
- First stock build (VMAPPLE) is arm64e (PAC). Kryo 470 = ARMv8.2, no PAC -> SWEET must build plain arm64
  (HAS_APPLE_PAC is only defined for __arm64e__, so arm64 drops PAC automatically).
- Template: VMAPPLE (16K pages, GICv3 code in pe_fiq.c) minus APPLEVIRTUALPLATFORM hypercalls/paravirt PAC,
  plus BCM2837 (generic ARM: no APPLE_ARM64_ARCH_FAMILY Apple sysregs). Do not link the KDK lib<cfg>.os.*.a.
- Timer: XNU expects it on FIQ (sleh_fiq -> rtclock_intr). SWEET: GIC Group 1, so sleh_irq must ack ICC_IAR1,
  route INTID 19 to the same timer path, SGIs to cpu_signal_handler, EOI via ICC_EOIR1.
- SMP/interrupts: open-source AppleARMSMP (USE_APPLEARMSMP) needs an IOInterruptController (AIC role) and an
  IOPMGR (CPU power -> PSCI CPU_ON via SMC). Plan: built-in IOKit classes (SweetGIC, SweetPMGR, platform
  expert) compiled into the kernel and matched via iokit/KernelConfigTables.cpp -> no closed kexts needed.
- Debug: xnu patch 0003 sweet-fbcon = kprintf drawn on the framebuffer (ADT node "sweet-fbcon").
- ADT /arm-io ranges must not map to parent 0 (pe_arm_get_soc_base_phys()==0 disables serial): use parent 0x1000000.

## Status 2026-10-14 late: first XNU boot attempt
- SWEET kernel builds (CI run 38635343732, patches 0001-0009). Verified offline: arm64, no PAC, no >v8.2 code,
  70300 classic relocs all in range (slide 0 = no loader work), entry = __start.
- Boot: shim loader worked (initrd 0x846F0000-0x855FE3E0, BOOTARG 0xB1FF8000, JUMP 0xB146A488) but screen stayed
  red -> xnu died/hung before serial_init (fbcon). kprintf is a no-op before STARTUP_SUB_KPRINTF.
- Historical next-step plan (patch 0010, now implemented and built; see active handoff above): early fb debug channel
  1. start.s start_first_cpu (after mov x20,x0 / mov x21,#0): PA marker band (MMU off, direct store to 0x9c000000).
  2. start.s after both create_bootstrap_mapping calls: add ONE block entry to the existing V=P L2 table
     (x25 + 2*PGBYTES; do NOT call create_bootstrap_mapping again: fb and RAM share L1 entry 0, it would replace
     the L2 table). Entry = TYPE_BLOCK|VALID|SH(OUTER)|ATTRINDX(CACHE_ATTRINDX_WRITECOMB=1)|AF|PNX|NX|0x9c000000,
     index = (va & ARM_TT_L2_INDEX_MASK) >> ARM_TT_L2_SHIFT.
  3. new osfmk/arm64/sweet_early.c (+files.arm64 entry): sweet_early_mark(n) colored bands at screen bottom and
     sweet_early_putc using iso_font via VA=PA while the bootstrap TTBR0 is live; disable before
     arm_vm_init's set_mmu_ttb(invalid_ttep) (arm_vm_init.c:2148).
  4. markers in arm_init after PE_init_platform, ml_parse_cpu_topology, cpu_bootstrap, kernel_startup_bootstrap,
     cpu_init, before arm_vm_init.
  5. panic hook at top of panic_trap_to_debugger: va_copy + _doprnt(fmt, &copy, sweet_early_putc, 16).
  Verify with tools/xnu-cc.py (compile+symbols) and patch-order simulation before the single CI run.

### 2026-11-25 00:50 — round p ready (bundle sweet-bundle-p, run 45512090043)
- Kernel 45509511439: 0149 (presenter reads each source row once), 0150 (profiler: kernel pcs per target, `PRF KT`).
- pbwrap 45509676296 now also builds sweet-boot with the streamed outbox (256 KB buffer instead of a 32 MB static one,
  which got it jetsam-killed at its per-process limit and left stale fetches).
- payload-p = payload-o + this kernel, `sweetfb_fbcache=0 sweetquiet=20`.
- drop-p: root.cmd runs sweetsym on backboardd's hottest shared-cache pcs (sym-o.in, slide 0x1b248000) and sweetfind for
  the poster extensions. Purpose: last data before the GPU fixes (blur shader translations, per-frame CPU cost, slot overlap).

### 2026-11-25 01:05 — payload-p observed; the GPU bottleneck is cache maintenance (0151, 0152)
- Fetch stale again: the old sweet-boot ran first, installed the new one, then was jetsam-killed writing the outbox.
  The next boot runs the new one.
- Presenter copy 13.4 ms of which source rows 1.65 ms: the reads were not the cost, the per-pixel work is (0152).
- Swaps while animating: 71 in 10 s (~7 fps). backboardd up to ~50-70% of one CPU, about half in the kernel.
- `PRF KT backboardd.orig` (0150): clean_mmu_dcache 38%, ml_set_interrupts_enabled 22% (samples deferred to the
  interrupt re-enable, i.e. the set/way clean), CleanPoC_DcacheRegion 14%, SweetMaliUserClient::submit 7%.
  Cause: every queued SUBMIT cleaned all imported pages (36 imports, 14.3 MB, two 5.9 MB surfaces), every wait
  invalidated them; above c_bulksize_op that is a set/way clean of the local core only (also not SMP-correct).
- User leaf 61% at mach_msg2_trap+8 (unslid 0x1c2611030): the IOKit calls into that kernel time.
- Mali: GPU ~40% busy, slots never overlap, 823 MHz: the GPU waits for the CPU.
- **0151**: mode bit 2 (`kSweetMode` 3): the client keeps its imported pages coherent; the kernel skips the per-SUBMIT
  clean and the post-wait invalidate. Boot-arg `sweetmaliself=0` refuses it. PanVK's sweet.drm.c asks for mode 3 when
  `SWEET_MALI_SELF_COHERENT=1` (falls back to 1 on an old kernel). SweetMTLDriver sets it unless
  `/var/sweet/mali-kernel-clean` exists. The frontend's flushSurfaces now also cleans/invalidates (DC CIVAC by address,
  at commit and at finish) the no-copy buffers, buffers over surfaces and textures on such buffers among the command's
  resources.
- **0152**: scaled blit without per-pixel branches (avg(p,p) == p; second index precomputed; vertical blend per row).
- Fallbacks if the picture breaks: drop `/var/sweet/mali-kernel-clean` (one file) or boot-arg `sweetmaliself=0`.

### 2026-11-25 11:20 — payload-q observed (0151 works), round r
- User: more fluid, no glitches, still far from 60. `a client asks for mode 3: ... no cleaning here`.
- backboardd kernel: no cache maintenance left; mach_msg2_trap leaf 2738 -> 579 samples. Residue: msdc_dma_xfer
  (eMMC DMA busy-wait) and ccsha256 (code-page validation), and ml_set_interrupts around them.
- Swaps 92 in 10 s while animating (~9 fps). Telemetry: simple commits (rp1 dr8) complete in 3.6 ms; heavy ones (rp8
  dr150, blur) 50-60 ms; rp1 dr70 31 ms. ~39 GPU chains per frame (~19 batches) for ~3 Metal passes: the runtime splits
  Metal passes into render-pass instances (metal2vulkan render.rs `next_instance`; barriers between instances), each a
  full fragment job. Next: find the split reasons (round r counts chains per commit: `ch` in the K rows).
- metal2vulkan: framebuffer fetch needs rasterizationOrderColorAttachmentAccess or pixel interlock; PanVK has neither,
  so those pipelines are refused (likely among QuartzCore's 4 kernels / 8 pairs that fail).
- backboardd user time: ~20% in device answers (MTLPixelFormatGetInfoForDevice / MTLGetTextureLevelInfo... ->
  askAnswer -> supports_family/families::audit/format_answers, rebuilt each call). Round r memoizes them per
  (selector, argument).
- 0152 made the blit slower (17.3 ms vs 13.4): removed.
- Round r: kernel without 0152, PanVK exporting `sweet_drm_submits`, frontend K rows with `ch` (chains sent between
  commit and completion), drop with sym-q.in (shared-cache pcs not named yet, slide 0x4fa08000).

### 2026-11-25 22:30 — rounds s/t observed; plan: CoreAnimation on GL (HakiOS approach)
- Round s: no crash (flushMapped). `Z split0`: metal2vulkan never splits passes. `ch` per commit: rp1 dr7 -> 2 chains,
  rp4 dr45 -> 37, rp11 dr88 -> 63: about half a chain more per draw.
- Round t (PanVK batches by caller): ~1050 render passes (end_subpass), ~1050 `copy_draw` (vk_meta image copies by a
  draw, ended by CmdEndRendering), ~2140 compute dispatches (cmd_dispatch <- CmdDispatchBase), 111 clear_color_image,
  19 blits. So each Metal pass costs the pass + an image copy + 2-3 dispatches. Suspect: metal2vulkan's IOSurface
  textures rendered through a kept/shadow image with copy in + merge back (linear_attachment.rs, linear_merge.rs,
  shadow.rs). Round u (bundle 45703207591): call sites four deep + the runtime's nonzero work counts in
  /var/tmp/sweetm2v-counts.backboardd.orig.txt, to name the path before fixing it.
- **HakiOS / Jesvi-iOS** (github.com/jesvi-eulah/Jesvi-iOS, MIT except the kernel; S20 Exynos 990, iOS 16.5):
  backboardd's CoreAnimation draws with its **OpenGL ES renderer** (CA::OGL::GLESContext), not Metal, on Mesa
  Panfrost through OSMesa (ES profile patch) and their `userland/src/eagl.c` (EAGLContext replacement:
  initWithAPI, getMacroContextPrivate dispatch table from eagl_slots.txt, texImageIOSurface / attachImage zero-copy
  via glEGLImageTargetTexture2DOES with the IOSurface ID, imported by their kernel). Metal is off system-wide; CA on
  Metal in backboardd crashed for them. ~75 fps median at 1080x2400 on Mali-G77 MC11.
  Plan after round u: (1) our Mesa 25.0.7 OSMesa build with GLES (their osmesa-es-profile.patch) and EGLImage from
  an IOSurface through SweetMali IMPORT_HOST; fix drawtest (all pixels 0); (2) eagl.c ported to 16.7.16 (25 QuartzCore
  constants in inject.c to re-find: resolve on device via C++ typeinfo names / vtables instead of fixed addresses);
  (3) backboardd off the metal.allow list so CA picks GL. Apple binaries stay out of git.

### 2026-11-25 23:00 — round u observed; round v = CoreAnimation on OpenGL ES (all three steps)
- Round u: `shadowed_textures=24 shadow_copies=501` over 512 render passes; PanVK sites:
  vk_meta_copy_buffer_to_image <- CmdCopyBufferToImage2 (365 by a draw + 146 by compute) = metal2vulkan's shadow
  copies of textures over buffers that no linear image aliases (shadow.rs). Reason not logged yet (Degradation text).
- Round v (bundle sweet-bundle-v, run 45707092114: xnu 45591283592, panvk 45701349534, metal2 45705381416,
  pbwrap 45509676296, mesa-ios 45705376136):
  - mesa-ios: Mesa 25.0.7 OSMesa, gles2 on, PanVK's shim (WC mappings, queued mode, IMPORT_HOST), HakiOS's
    osmesa-es-profile.patch, EGLImage = IOSurface ID -> osmesa_surface_resource (IOSurfaceLookup, BGRA, page-aligned
    base, sweet_drm_import_host, resource_from_handle with the surface's row pitch); glEGLImageTargetTexture2DOES is
    not exported but reached through OSMesaGetProcAddress. mkeagl: 409 entries (356 passed on, 30 by hand, 23 none).
  - tools/sweetgl: HakiOS eagl.c/gl_osmesa.c/redwood_gl.h/eagl_slots.txt/mkeagl.py (MIT, NOTICE); log
    /var/tmp/sweetgl.log; dlopens OpenGLES.framework if EAGLContext is missing.
  - backboardd-wrap: with /var/sweet/gl (and the inj path) sets SWEET_GL=1 and adds libsweet-gl to
    DYLD_INSERT_LIBRARIES; sweetinject dlopens it under SWEET_GL; SweetMTLDriver refuses backboardd under SWEET_GL.
    Crash fallback: third launch in 30 s -> backboardd.orig, Metal, no library. Off switch: delete /var/sweet/gl.
  - Coherency: the gallium client asks mode 1, so the kernel still cleans all imported pages per SUBMIT (correct,
    slow); mode 3 + eagl-side flushes is the next optimisation once pictures are right.

### 2026-11-25 23:20 — round v observed, round w
- Round v boot 1: drop installed, install-wrap replaced the wrapper and restarted backboardd; the wrapper chose
  **orig** (`/var/sweet/noinject` is on the phone), so no GL: Metal as before. Lock screen up to 600 swaps/10 s.
  The bottom-edge unlock swipe failed after that mid-boot restart; fine on the second boot.
- gltest/drawtest logs in the fetch are stale (they are not in the phone's sweet-boot.list): round w runs them
  from root.cmd.
- Round w (bundle 45710198297; mesa-ios 45708238041, metal2 45708241948): the wrapper puts libsweet-gl in
  DYLD_INSERT_LIBRARIES for the untouched program too; SweetMTLDriver refuses backboardd only under SWEET_GL **and**
  when `redwood_gl_function_refused` resolves (the library really loaded), else Metal as before.
- Research: nullarc (macOS on Radeon 780M, Metal on RADV): zero-copy IOSurfaces (linear images over the pages) took
  WindowServer CPU 77% -> 36%; a "surface keep cache" (CA re-wraps the same IOSurfaces every frame; keep the imports)
  took a dragged window 64-69 -> 116 fps. To do for both paths: cache osmesa_surface_resource imports by surface ID,
  and in the Metal frontend reuse textures/imports per surface.

### 2026-11-25 23:40 — research: same-SoC and MediaTek siblings (hackios.appaiproxy.com device list)
- **0xBEEBAD/hakios-mt6768** (Infinix Hot 20 X6826B, **MT6768 + Mali-G52 MC2, eMMC: our SoC**), HakiOS-based,
  iOS 16.5. docs/metal-x6826b-plan.md: CoreAnimation through their Metal driver (AIR -> NIR -> Gallium panfrost,
  no Vulkan) "92-96% of frames within 18 ms opening apps" at 720x1640 scale 2 (fbscale=2 fbfit=3: native panel
  size, "without it the kernel scales every frame, 7 ms each"), mali_mhz=800; OpenGL ES path (camtl=0) "clean".
  Correctness problems were in their async path (rwm_async=0 rwm_finish=1 fixed the "breakcore"). Also: system
  wallpaper working (docs/x6826b-wallpaper.md: PosterBoard angels, mediaserverd, CollectionsPoster), CONNSYS Wi-Fi
  plan for MT6768 (docs/wifi-x6826b.md, Russian), SCP sensor hub accelerometer. Kernel drivers under kernel/ (APSL).
  => The Mali-G52 MC2 can hold ~60 fps for CoreAnimation; our gap is the stack (metal2vulkan shadows/copies),
  supporting the GL path, and rendering at the panel's own size.
- **open-mapple** (realme 8i, MT6781 / Mali-G57 MC2 Valhall JM): xnu_kernel_mediatek_common = xnu-8796.141.3 with
  **ios-sweet's** and ios-viva's patch series, MediaTek Wi-Fi/Bluetooth/audio/haptics/battery/torch working in
  Release 1 (iOS 16.7.16), cellular over CCCI in progress; mapple_gpu_mali (Metal on Panfrost, Valhall only;
  Bifrost "early"). Reference for the MediaTek peripherals later.
- Clones (local only): /home/claude/ext/{hakios-mt6768,xnu_kernel_mediatek_common,mapple_gpu_mali,
  xnu_device_realme_spaced,jesvi,nullarc}.

### 2026-11-25 23:55 — round w observed, round x
- Round w: **gltest "OpenGL drew the triangle", drawtest all 4 OK** (new Mesa build with PanVK's shim: WC mappings).
  The wrapper set SWEET_GL and DYLD_INSERT_LIBRARIES for backboardd.orig (log: "OpenGL ES for CoreAnimation"), but
  no /var/tmp/sweetgl.log and backboardd asked mode 3 (Metal): dyld ignores DYLD_INSERT_LIBRARIES for the untouched
  platform binary. The driver's dlsym check kept Metal on (no fall to software). (The 97-launch loop in
  sweetwrap.log is an older boot.)
- Round x (bundle 45713030773, mesa-ios 45711982053): with /var/sweet/gl the wrapper takes backboardd.inj (whose
  sweetinject dependency dlopens libsweet-gl under SWEET_GL) whatever /var/sweet/noinject says.

### 2026-11-26 00:00 — round x observed; 0153 (AMFI policy) for round y
- Round x: libsweet-gl loaded into backboardd.inj (sweetgl.log: 8 of 8 EAGLContext methods replaced), but
  backboardd.inj aborted twice: "IOHIDEventServiceUserClient: backboardd.inj is not entitled" (touch and buttons
  user clients refused) -- the .inj copy's entitlements are not honoured now. Third launch: orig, Metal.
- **0153** (bsd/kern/sweet_amfi.c): a MAC policy named "AMFI" answering __mac_syscall("AMFI") 0x5a (dyld policy:
  0xff, everything allowed -> DYLD_INSERT_LIBRARIES works on platform binaries) and 0x60 (boot-arg state 0x86 "not
  enforcing": ExtensionKit then reads the extension-point table; without it every app extension is refused, per
  HakiOS kern_minimac.c -- likely PosterBoard's missing poster extensions). Boot-arg sweetamfidyld=0 = old behaviour.
- Wrapper: GL path back on backboardd.orig via DYLD_INSERT_LIBRARIES (gl = count <= 2 && /var/sweet/gl).
- Builds: xnu 45714408289, mesa-ios 45714410957.
- Round y: bundle y (run 45716478753, kernel sha256 388bc46c...), `payload-s.bin` = payload-r's ADT and boot-args + this
  kernel (sha256 445b2bee...), drop-y = bundle drop + /var/sweet/gl (noinject stays on the phone -> orig + DYLD_INSERT).
  Look for: "SWEET AMFI: dyld policy asked (backboardd...)", sweetgl.log in backboardd.orig, "boot-arg state asked".

### 2026-11-26 00:40 — round y observed: GL in backboardd.orig, SIGSEGV memmove 0x30; 0154 for round z
- 0153 works: "SWEET AMFI: dyld policy asked (launchd): everything allowed", "boot-arg state asked (lsd): not
  enforcing"; libsweet-gl is in backboardd.orig (PRF I image list), HID clients fine. CoreAnimation made its
  OpenGL ES 3.1 context (Mali-G52 Panfrost), compiled shaders, attached the 828x1792 BGRA target, then died: three
  times `CRASH backboardd.orig sig 11 ... pc _platform_memmove+0xb0 far 0x30`, bt all QuartzCore. Fallback Metal.
- Cause (from pixel3-ios, same 20H392, built on our SweetSurface): the GL renderer calls IOSurfaceWrapClientImage
  (IOSurfaceRootUserClient selector 6) -- kernel log shows "SWEET SURF: backboardd.orig sel 6" right before the
  crash -- and our externalMethod's default case answered success with a zeroed reply (state page at 0).
- **0154**: selector 6 wraps the caller's range (IOMemoryDescriptor::withAddressRange + prepare, completed in
  free), IOSurfaceAddress creates likewise (app icons were going to be blank). Boot-arg sweetsurfwrap=0 = refuse.
- eagl.c: crash recorder (registers, dladdr callers, last 32 GL calls) and /var/sweet/glargs (extra switches).
- Builds: xnu 45719688793, mesa-ios 45719030800, bundle z 45721118706.

### 2026-11-26 01:00 — round z observed (GL holds); round aa (GL mode 3, no deep framebuffer, glwait=0)
- Round z (payload-t, 0154): **no backboardd crash**; backboardd.orig on OpenGL ES for the whole boot; 35 wraps
  ("wraps the caller's memory"), selector-6 client images (glyph masks A008, gradients RGhA, icons BGRA).
  User: faster, a moment of 60 fps; lock screen now shows a red striped wallpaper (was black).
- Numbers: 164-201 swaps/10 s (~16-20 fps), FB copy 13.6 ms a swap; GL frames 17-20 ms for ~14 draws (5-6 ms
  waiting in glFinish). backboardd 70% of a CPU, **60% of it kernel**: clean_mmu_dcache 37%, ml_set_interrupts 15%,
  FlushPoC 11%, CleanPoC 7% -- the per-SUBMIT clean of every imported page (Gallium asked mode 1).
- 'b3a8'/'w30r' (deep) offscreen targets refused by eagl ("not done") -> glDrawElements 0x506.
- Round aa (mesa 45724681348, bundle 45725249245, drop-aa, payload stays payload-t):
  - sweet-drm: SWEET_GL_SELF_COHERENT=1 -> mode 3; host imports tracked (handle/address/size, dropped at GEM_CLOSE),
    sys_dcache_flush'ed before each SUBMIT: < 1 MB every SUBMIT, >= 1 MB once a frame (sweet_drm_frame_mark() from
    eagl frame_end). Kill: /var/sweet/gl-kernel-clean.
  - eagl: CAEnableDeepFramebuffer = NO (pixel3-ios does the same).
  - /var/sweet/glargs = "glwait=0" (SweetFB 0140 already waits for the frame's GPU chains). Delete to restore.

### 2026-11-26 01:10 — round aa observed: kernel cleaning gone, GL frames 3-5 ms; glwait=0 crashed Mesa
- "SweetMali: a client asks for mode 3: ... keeps its imported pages coherent itself"; libsweet-gl: frame mark found.
- backboardd 8-14% of a CPU (was 70%); clean_mmu_dcache/FlushPoC/CleanPoC gone from its kernel profile. GL frames
  3-5.5 ms (were 17-20 ms), ~1.5-2.3 ms of it waiting. 159-222 swaps/10 s; FB copy still 13.6 ms a swap.
- One backboardd crash (user: SpringBoard restarted on the jiggle long-press): crash recorder ->
  SIGSEGV in Mesa pan_preload_fb_part <- jm_preload_fb_v7 <- submit_batch <- panfrost_flush <- _mesa_fence_sync
  <- our glFenceSync (eagl's frame-end fence flush, taken only with glwait=0). Launch 2 went on on GL.
- 'b3a8'/'w30r' offscreen targets still "not done": CAEnableDeepFramebuffer only concerns the display's own
  framebuffer (already BGRA here). Those layers need eagl to draw them into a texture of its own.
- drop-ab: /var/sweet/glargs = glwait=1 (back to glFinish at frame end).

### 2026-11-26 01:30 — round ab: the backboardd crash is a Mesa 25.0.7 bug; round ac
- Round ab (glwait=1) crashed the same way: SIGSEGV in pan_preload_fb_part, under QuartzCore's own glFenceSync
  (slot 0x1860 -> _mesa_fence_sync -> panfrost_flush -> submit_batch -> jm_preload_fb_v7), so not glwait.
- Disassembly: pan_pool_alloc_aligned(pool, 0x20, 0x20) (two ATTRIBUTE_BUFFERs) then `str q0, [x0, #0x100]`:
  pan_fb_preload.c `pan_cast_and_pack(varying_buffer.cpu + pan_size(ATTRIBUTE_BUFFER), ...)` -- the macro casts
  its argument without parentheses, so the padding descriptor went 16 descriptors (0x100 bytes) on. It silently
  overwrote pool memory (GPU descriptors) and faulted when the allocation ended a buffer. patch-mesa.py 4e adds
  the parentheses. (26.2.7 has the same line; PanVK does not use pan_fb_preload.c.)
- Round ac: mesa 45727595311, bundle 45728286940, glargs back to glwait=0.

### 2026-11-26 01:45 — round ac observed: GL stable; next bottleneck = the panel copy; payload-u
- Round ac (drop-ac, payload-t, glwait=0, Mesa preload fix): **no backboardd crash** (jiggle mode, apps, Control
  Center tried by the user). User: apps open almost at once; Safari takes a few seconds.
- 91-226 swaps/10 s. backboardd's display thread: leaf mostly mach_msg2_trap (kernel calls): the panel copy in
  SwapEnd = 13.6 ms per swap (828x1792 -> 720x1604 filtered scale, 0139), plus panfrost_bo_create/bo_cache_fetch
  per frame (transient BOs: to look at).
- **payload-u** = payload-t + `sweetfb_w=750 sweetfb_h=1624 sweetfb_crop=1`: 375x812 pt @2x (the iPhone X's points;
  hakios-mt6768 presents the same 750x1624 one-to-one, "without it the kernel scales every frame, 7 ms each"), the
  panel shows the centre 720x1604 with a plain row memcpy (15 columns cut each side, 10 rows top/bottom). Touch maps
  the panel onto the whole presented display (native default), so up to 15 px off at the edges: to fix in SweetHID if
  this stays. Same kernel, drop-ac stays; one boot. Revert: payload-t.

### 2026-11-26 10:45 — payload-u observed; 0155 (fast scaled blit); bundle ad
- payload-u (750x1624 one-to-one): copy **~1 ms** a swap (was 13.6 ms), no crash, backboardd on GL; but the
  user saw only black with the home indicator (lock screen without poster/clock; 4-9 swaps per 10 s). Not chased:
  back to 828x1792.
- **0155** (commit 9da97a7): scaled_blit builds each panel row branch-free in a cached buffer (the neighbour index
  at + blend, avg(a,a) == a) and memcpy's it into the panel. xnu 45792012972, bundle ad 45794247403 (mesa as ac).
- Next: payload-v = payload-t's boot-args (828x1792 scaled) + this kernel; drop-ac stays on the phone.

### 2026-11-26 11:20 — payload-v observed (0155 slower); 0156 GPU-scaled panel frames; bundle ae
- payload-v (0155): copy **19 ms** a frame (worse than 13.6): CPU scaling in the kernel is compute-bound (no NEON
  there). User: fluid, not 60; lock-screen wallpaper as before, home screen wallpaper black. PosterBoard sig 5 once.
- **0156** (sweet_mali.c + SweetFramebuffer.cpp): sysctl sweetmali.fbshadow -- write {src,dst} after a draw, read
  {panel w,h, presented w,h, last 4 swapped surfaces}; at a swap the display copies src's shadow one to one if it was
  drawn since the last swap (else scales src as before). Stats line adds "GPU-scaled N, scaled here N".
  0155 removed. Boot-arg sweetfbshadow=0 off.
- eagl.c: shadow_look() each frame end; shadow_draw() after the mirror blit for a swapped surface of the presented
  size: IOSurface 720x1604 BGRA of ours as a texture, glBlitFramebuffer GL_LINEAR, then the pair to the kernel.
  /var/sweet/gl-noshadow off.
- Builds: xnu 45797255780, mesa 45798671264, bundle ae 45799954487.

### 2026-11-26 11:50 — round ae observed (0156 works); round af; Mapple link found
- Round ae: "SWEET FB: frames come scaled by the GPU (surface 8 for 2), copied one to one"; copy **1.4 ms** when
  GPU-scaled; 182 of 249 swaps GPU-scaled, 67 scaled in the kernel (swaps with no new draw -> shadow not "fresh").
  No crash. User photo (Spotlight + keyboard): correct orientation; fine diagonal hatching on light blurred
  materials (likely CA's material noise/dither texture at the wrong scale; same as the "red striped" lock screen).
- Round af (xnu 45801521190, mesa 45801525175, bundle 45803857455): the last shadow serves swaps without a new draw;
  eagl draws shadows for in-place targets too; glargs `glwait=0 glblit=0` (CA draws straight into the surfaces,
  no private texture + 6 MB blit a frame).
- **Mapple link** (open-mapple: xnu_kernel_mediatek_common bsd/dev/usb_link.c APSL, mapple_build/tools/mapple-link.py
  MIT, mapple_userland/tools/mappled MIT): MUSB peripheral by polling, vendor-class link with live log, push/pull,
  run (mappled), on MT6781. MT6768 (live.dts): same MUSB at 0x11200000 (mt6768-usb20, 16 eps), T-PHY
  generic-tphy-v1 at 0x11cc0000 with u2 port at 0x11cc0800 (MT6781: 0x11ca0000 + 0x300). Proposed to the user as
  a parallel port (needs pyusb + libusb on the PC). Clones in /home/claude/ext/{mapple_build,mapple_userland,
  xnu_kernel_mediatek_mt6781}.

### 2026-11-26 12:20 — round af observed; round ag (0157 WAIT_BO per buffer, metal2 sharedMemorySize)
- Round af (payload-x, drop-af, glargs glwait=0 glblit=0): 199/201 and 149/149 swaps GPU-scaled, copy ~1.4 ms; no
  backboardd crash; Preferences sig 6: "-[NativeBridgeMetalDevice sharedMemorySize]: unrecognized selector".
  Profile: panfrost_bo_create / pan_kmod_bo_alloc / panfrost_bo_mmap / drmIoctl heavy; Mesa 25.0.7 pan_bo.c
  panfrost_bo_cache_fetch asks WAIT_BO(timeout 0) per cached BO and the kernel answered with the client's newest
  chains -> every cached BO busy while the GPU worked -> new BO + mmap per batch.
- **0157** (SweetMali.cpp waitBO): fences = fUnnamed ? fLast : b->used (as freeBuffer). metal2: sharedMemorySize =
  hw.memsize. User: "a bit better" (decide on numbers). HANDOFF.md added; daily midnight task updates it.
- Builds: xnu 45806130887, metal2 45805702530, bundle ag 45808280794; payload-y (payload-t boot-args + this kernel),
  drop-ag (glargs glwait=0 glblit=0).

### 2026-11-26 12:30 — round ag observed (0157 works, Settings fixed); round ah = measurement only
- Round ag: no crash at all (Preferences fine). All swaps GPU-scaled, copy ~1.37 ms, 110-180 swaps/10 s.
  Profile vs af: pan_kmod_bo_alloc 329 -> 28 samples, panfrost_bo_create 992 -> 517, bo_cache_fetch gone: the BO
  cache now hits. Left in backboardd: drmIoctl/u_vbuf/draw validation, eagl surface_changed (checksum of non-shared
  IOSurfaces each frame, ~9% of backboardd's leaf samples), kernel SweetMaliUserClient::submit 21% of its kernel time.
  Display thread ~1200-1450 samples/10 s at 160-180 swaps (~7-8 ms CPU a frame on that thread, sampling 2 ms).
- **System-wide CPU hogs in every round:** launchd[1] ~110-114% of a CPU, vmd ~89% (visual voicemail daemon,
  telephony without CommCenter?), mediaserverd ~44%, logd ~25%. Not respawn loops (223 xpcproxy execs, mostly once).
- Round ah: payload-z = payload-y + `sweetprof=backboardd.orig,launchd,vmd` (NTARGETS is 3); drop-ah = only
  glargs `glwait=0 glblit=0 glstats=1` (frame line every 20 frames, summary every 200). Goal: where launchd and vmd
  spin, and steady-state GL frame cost.

### 2026-11-26 12:55 — round ah observed (measurement); round ai
- Steady-state GL frames (glstats=1): cost grows with draws, ~0.5 ms of CPU per draw (16 draws ~10 ms, 80 ~40 ms,
  153 ~100 ms); flush/wait/copy-out together ~1.5 ms. Inclusive profile: drmIoctl, panfrost_draw_vbo, u_vbuf,
  batch_submit/get_batch_for_fbo/pool_init (new batch per FBO switch), bo_mmap + make_unevictable (MADVISE).
- Mesa 25.0.7 pan_bo.c: panfrost_bo_unreference munmaps before panfrost_bo_cache_put, so every cache reuse maps
  again (IOConnectMapMemory64 here); cache_put/fetch also MADVISE (kernel only answers retained=1).
- launchd[1] 108-113% of a CPU (2/3 kernel; leaf __workq_kernreturn, kevent_id, mach_msg, write/open: workqueue
  churn), vmd 80-86% = /System/Library/PrivateFrameworks/VisualVoicemail.framework/vmd (kernel: footprint queries).
- Round ai (mesa 45812695902, pbwrap 45812700208, bundle 45813502411; payload stays payload-z):
  patch-mesa.py 4f (cached BOs keep their mapping, unmapped in panfrost_bo_free); sweet-drm answers MADVISE (0x48)
  itself; tools/sweetjob (list/remove launchd.plist jobs, keeps launchd.plist.sweetbak). root.cmd: sweetsym on
  launchd/vmd pcs (tools/pbwrap/sym-ah.in), sweetjob list, sweetjob remove VisualVoicemail.framework/vmd.

### Services switched off in the iOS root (to switch back on when their hardware works) — keep this list current
User's rule (2026-11-26): everything that works on an iPhone must work in the end; turning something off is only
temporary. Originals: /System/Library/xpc/launchd.plist.sweetbak (sweetjob keeps it), image build tweaks in
tools/sweet-root-tweaks.py.
| service | how | why | back on when |
|---|---|---|---|
| com.apple.CommCenter (cellular) | removed from launchd.plist at image build (sweet-root-tweaks.py) | no modem driver: crash loop, Setup blocked | modem/CCCI driver works (Open Mapple is doing MT6781's) |
| VisualVoicemail vmd | `sweetjob remove VisualVoicemail.framework/vmd` (round ai, 2026-11-26) | no telephony: ~0.9 of a CPU spinning, launchd 110% -> 80% without it | cellular works |
| VirtualAudio HAL plug-in | moved to /Library/Audio/Plug-Ins/HAL.disabled (image build) | mediaserverd crash | real audio driver |
| bluetoothd, fairplayd.H2 | sweetsvc (/var/sweet/svc-disable -> launchd disabled.plist, since 2026-11-14) | each restarted ~335 times a boot (no Bluetooth; FairPlay) | Bluetooth driver works / FairPlay needed for App Store apps |
| lskdd (com.apple.lskdd, runs as _fpsd) | sweetsvc (/var/sweet/svc-disable += lskdd, drop-air31, 2026-12-16; from the boot after) | started 765 times in one boot of air_fetch45 (~1/s, each with an xpcproxy; exits at once: FairPlay is off, fairplayd.H2 above) | with fairplayd.H2: FairPlay needed for App Store apps (/var/sweet/svc-enable lskdd) |
| BTAudioHALPlugin.driver (mediaserverd's Bluetooth audio) | moved to /System/Library/Audio/Plug-Ins/HAL.disabled (root.cmd, round al) | with bluetoothd off it looked up com.apple.BTAudioHALPlugin.xpc ~2200 times/s: launchd 78%, mediaserverd 47% | together with bluetoothd |
| driverkitd | `sweetjob remove com.apple.driverkitd` (round au, 2026-11-27; the S7 does the same with heronoexec) | jetsam-killed at once, restarted every 10 s by an xpc event during LaunchServices' rebuild (47 times), ReportCrash 16 % | a DriverKit driver is needed (none on this phone) |
| axassetsd (com.apple.accessibility.axassetsd) | `sweetjob remove com.apple.accessibility.axassetsd` (2026-11-27; the S7 removes sirittsd for the same reason) | launches the TTS audio units KonaSynthesizer / MacinTalkAUSP / SiriTTSSynthesizerAU "speculatively", each dies with SIGABRT (36+36 exits in one log) | real audio driver; then check the synthesizers start |
| Apple video decoder (AppleAVD) | not there: HEIC/HEVC decodes to empty pictures (0 of 2500560 pixels lit) | no hardware | software HEVC/H.264 decoder in VideoToolbox; later MediaTek VDEC |

### 2026-11-26 14:05 — round ai observed; 0159, 0160 queued
- Round ai (drop-ai, payload-z; second boot after a black-screen boot, see 0158): per draw ~220 us (was ~500),
  average GL frame 15-16 ms at ~60 draws (was 22-25 ms at ~50), up to 289 swaps/10 s; launchd 80%, logd 5%, vmd gone.
- First boot attempt of ai stayed black from the start: log shows iOS ran fine; ovl0's four layers were Android's
  (SurfaceFlinger still composing at the jump) and all were turned off -> **0158**: point L0 at the framebuffer (con
  0x8031ff, 720x1604, pitch 2880) when no layer shows it (boot-arg sweetovltake=0 off). Untested.
- sweetsym (launchd): __workq_kernreturn, kevent_id, mach_msg, __sendto/_os_log_simple_send, __write_nocancel via
  stdio __swrite/__sflush, lstat, proc_info, __mac_syscall, sync, posix_spawn: launchd is logging (what: next).
- Kernel: SweetMaliUserClient::submit's walk of all 4096 buffers to mark imported ones = ~1/3 of backboardd's kernel
  time (~1600 SUBMITs/s) -> **0159** list of imported indices. sweetaccel-d: every accelerator request forwarded with
  a 1 ms poll (backboardd selector 0x21 ~1500 times a fetch) -> **0160** answered in the kernel as the daemon did
  (boot-arg sweetacceld=1 forwards again).

### 2026-11-26 18:30 — round aj observed; round ak (sRGB display, wide-colour targets, kernel frames, live launchd log)
- Round aj (payload-aa = 0158+0159+0160, drop-aj): 0159 works (SweetMaliUserClient::submit gone from backboardd's
  kernel profile); up to 424 swaps/10 s; ~215 us a draw, 16.6-18 ms a frame at 76-81 draws; panel copy ~1.3 ms, all
  GPU-scaled. 0158 not exercised (L0 already ours). launchd 77-78%, mediaserverd 44-47%, sweetaccel-d 9-15%.
- launchd's and mediaserverd's kernel time is ~80% one pc in ml_set_interrupts_enabled_with_debug. Checked: NOT the
  serial console (sweetfb_noconsole=1 mutes _cnputs after the first swap; kprintf masks interrupts but nothing in
  steady state calls it). The profiler's cross-call is taken only where interrupts come back on, so all masked time
  (scheduler, waitq, IPC under splsched) lands there -> **0161**: the profiler keeps the interrupted kernel lr and fp
  chain (PRF KC lines), to see who masks them.
- Control Center (photo): connectivity toggles blank, Focus glyph missing; sweetgl.log: 167 x 'b3a8' + 10 x 'w30r'
  attachImage "not done", 326 glDrawElements 0x506. Root cause found in Jesvi-iOS (xnuloader/loader.c): the iPhone X
  /product "artwork-display-gamut" = P3 makes iOS treat the screen as extended colour (BGRA10_XR targets, WebKit
  tiles). Round ak: payload ADT /product:artwork-display-gamut = sRGB (tools/repayload.py --adt-str), MobileGestalt
  cache moved aside (root.cmd, original kept as .sweetbak); eagl.c also draws any remaining 'b3a8'/'w30r' target into
  a private RGBA8 texture (not copied back; glwide=0 refuses them as before).
- MobileSMS/MobileSlideShow sig 6, same stack (to name: tools/pbwrap/sym-aj.in, slide 0xad90000); an older MobileSMS
  report: SIGSEGV in CI::GLContext::GLContext (CoreImage's icon compositor took the OpenGL ES path in the app).
- sweet-boot: /var/sweet/outbox.list names files whose last 256 KB go to the outbox every 10 s (launchd.log live).
- sweetaccel-d no longer started (tools/pbwrap/sweet-boot.list, also in drop-ak): idle since 0160 but 9-15% of a CPU
  (SweetAccelControl selector 0 waits in 1 ms polls). Not an iOS service: nothing to switch back on unless
  sweetacceld=1 is used.
- Round ak files: bundle 45869180085 (xnu 45867350313, mesa 45867353845, pbwrap 45867357678, panvk 45701349534,
  metal2 45805702530); payload-ab = payload-aa's boot-args + new kernel (0161 verified: sweet_prof_cpu 440 -> 1192
  bytes) + ADT gamut sRGB (sha256 364680e3...); drop-ak.zip sha256 1ae35972... (bundle drop + var/sweet root.cmd,
  glargs, gl, sym-aj.in, outbox.list + usr/local/etc/sweet-boot.list).
- References checked 2026-11-26 18:45: Jesvi-iOS, pixel3-ios, hakios-mt6768/-a22/a22-5g/hk, open-mapple repos, nullarc:
  no new commits. hackios.appaiproxy.com: Moto G05 page = only ours. New useful reference: **wardevsa/ios-a5xelte,
  branch herolte** (Galaxy S7, Mali-T880, iOS 16.7.16 GPU SpringBoard; cloned in /home/claude/ext/s7-herolte): same
  eagl lineage; surface_changed 12.5% -> 0.9% by one eighth of the rows a frame (taken into our eagl, built for round
  al: glsums=1 = old way); 'b3a8' kept and converted 10-bit XR <-> BGRA into/out of both planes (if sRGB does not
  remove b3a8, that is the complete version of our private-texture fallback); iOS 26 Metal on Mali Midgard in progress.

### 2026-11-26 19:10 — round ak observed; round al (Bluetooth audio lookup storm, CA census, Messages/Photos scan)
- Round ak (payload-ab, drop-ak), user: home wallpaper still black, lock screen red-to-black gradient, Control Center
  toggles without glyphs once fully open (glyphs visible while it is being pulled down). GL log of the boot: no
  'b3a8'/'w30r' any more (sRGB worked for that), 0 GL errors: the glyphs are a different problem.
- **launchd/mediaserverd CPU found** (live launchd.log): 148392 "failed lookup: name = com.apple.BTAudioHALPlugin.xpc,
  requestor = mediaserverd" in 68 s (~2200/s; bluetoothd is disabled by sweetsvc). 0161's kernel frames agree: launchd
  in kevent/workq/mach_msg receive, mediaserverd in mach_msg send. Round al moves BTAudioHALPlugin.driver aside.
- Messages/Photos (sweetsym): uncaught ObjC exceptions (abort from terminate; Messages from a MobileIcons dispatch block,
  Photos rethrown in the main run loop); reason not known -> sweetscan gets MobileSMS,MobileSlideShow (payload-ac).
- Wallpaper leads: a22-5g docs/x6826b-wallpaper.md (MT6768): gradient-only = CollectionsPoster without mediaserverd's
  HEIC decode (VTTileDecompressionSession); mediaserverd also needs nanoregistryd/nanoprefsyncd/mediaremoted, and its
  AppleCVAPhoto asks Metal for a library at a nil URL. S7 port: HEIC decode came out empty there, wallpapers converted to
  PNG under the same names. First see what mediaserverd does without the lookup storm.
- Control Center glyphs: glcensus=1 this round (draws CoreAnimation makes with no program that are not drawn).
- Round al: payload-ac (payload-ab + sweetscan), drop-al = bundle sweet-bundle-al (mesa 45870264243: surface_changed
  one eighth a frame) + root.cmd (HAL plug-in, cat disabled.plist), glargs + glcensus=1.
- Round al bundle is **sweet-bundle-al2** (45871665500: pbwrap 45871550324 = sweet-boot outbox.list tail 1 MB); root.cmd
  also runs sweetjob list and sweetfind (poster data under /private/var/mobile/Library, files in /Library/Wallpaper).

### 2026-11-26 19:40 — round al observed; round am (wallpaper: screen class + PosterBoard's own log; CC trace)
- Round al (payload-ac, drop-al): **launchd 78% -> 0-9%, mediaserverd 47% -> 0%**; idle CPUs 2-12% busy (were
  50-80%). No app crash (MobileSMS stayed up). GL census (glcensus=1): no draw refused or left undrawn, so the
  Control Center glyphs are not a missing CoreAnimation function.
- disabled.plist: ours = bluetoothd, fairplayd.H2; the rest (bootpd, dhcp6d, magicswitchd.companion, relevanced,
  otpaird, ftp-proxy false) are iOS's own defaults. Jobs present: nanoregistryd, nanoprefsyncd.2, mediaremoted,
  PaperBoard, PosterBoard.
- Wallpaper: /Library/Wallpaper has iOS 16's wallpapers (7400 WWDC_2022, Clownfish...) for **375w-812h, 393w-852h,
  430w-932h @3x only**; our screen is 414x896 @2x -> WallpaperKit "no compatible wallpaper" (a22-5g run 256). Also:
  launchd.log (whole boot, 653 KB) shows PosterBoard spawned once and **no poster extension launched at all**, and
  PosterBoard runs its own binary (pbwrap was taken out in round k for its entitlements), so sweetposter is not in it.
- Round am: tools/sweetwk (watches NSUserDefaults getters while -[NSUserDefaults
  wk_ignoreLogicalScreenClassForWallpaperBundle] runs, sets a screen/ignore key to true for mobile+root in global and
  WallpaperKit/PosterBoard/SpringBoard/CollectionsPoster domains, re-checks in a new process); `sweetjob log LABEL FILE`
  (OS_ACTIVITY_DT_MODE=YES + StandardErrorPath in launchd.plist) for PosterBoard and PaperBoard -> /var/tmp/sweetlog-*.
  eagl: gltrace_draws fires at >= N. glargs: gltrace_draws=130 gltrace_frames=40 gltrace_place=100,330,260,520
  (around the first connectivity toggle, 828x1792 px) gltrace_look=1 gltrace_shaders=1; user opens CC first.

### 2026-11-26 20:30 — round am observed (trace crash, sweetwk, PosterBoard log); round an
- Round am: backboardd crashed opening Control Center: gltrace_look's glReadPixels on the display's 'BGRA' surface
  (util_format_b8g8r8a8_unorm_unpack, bad map). Before that the trace showed the four connectivity circles: CA draws
  each (program 5, 256x256 LUMINANCE_ALPHA circle mask, vertex colour 1 1 1 1, blend ONE/ONE_MINUS_SRC_ALPHA) into a
  117x117 offscreen texture, then copies it with a draw with no program (program 0) into another 117x117 texture: the
  circles are white groups that CA composites later (vibrancy); that composite is what to trace next (no look).
- sweetwk: -[NSUserDefaults wk_ignoreLogicalScreenClassForWallpaperBundle] answers NO and reads no NSUserDefaults key:
  not a preference. PosterBoard's stderr file (OS_ACTIVITY_DT_MODE=YES from launchd) stayed empty.
- Round an: `sweetwk retarget 375w-812h 414w-896h@2x~iphone` (Wallpaper.plist logicalScreenClass, .sweetbak kept;
  the Galaxy S7 port does this for 480w-853h@3x), sweetroot `restart NAME FILE` (PosterBoard, SpringBoard once after
  the retarget; backboardd.orig when glargs is newer: one boot per drop), glargs trace without gltrace_look + glcensus.

### 2026-11-26 21:00 — round an observed; round ao (CoreAnimation function hooks)
- Round an, boot 1: sweetwk retargeted 9 Wallpaper.plist (375w-812h -> 414w-896h@2x~iphone); restarts of SpringBoard
  then backboardd left the home gesture dead until the next boot (boot 2 fine, no restarts). Boot 2: still no poster
  extension launched (launchd.log), PosterBoard's stderr file empty (OS_ACTIVITY_DT_MODE from launchd does nothing).
- CC trace (frames 141-180, no crash): the four connectivity buttons are white circles (program 5, colour 1 1 1 1) in
  offscreen groups, composited onto the display with **program 0** (a draw with no program), then the glyph (program
  9, white) on top: white on white. eagl never logged "a draw with no program is CoreAnimation's function N": its
  ca_context is never set -- **our sweetgl never had HakiOS inject.c's GLContext::function_uniform hook**, so every
  function-drawn effect (vibrancy, colour matrix) is drawn as a plain picture. The S7 port says the same bug made the
  lock screen's vibrancy gradient "a red veil over the wallpaper".
- Round ao: tools/sweetgl/ca_hooks.c (from wardevsa/ios-a5xelte herolte, MIT; addresses for QuartzCore 20H392 =
  pixel3-ios blueeagl.c: vtable 0x1d5b2f6e8, +0x378 function_supported 0x1884b2164, +0x388 function_uniform
  0x1884b21ac, shader table 0x1d5b48a10; entries checked before writing; log /var/tmp/sweetca.log; glhooks=0 off,
  glsb3=1 gives function 40 a shader). mesa 45878203042. root.cmd: no SpringBoard restart any more.

### 2026-11-26 21:50 — round ao observed (hooks work); round ap (PosterBoard store reset)
- Round ao (drop-ao, payload-ac), user: lock screen black **without the red gradient**, "seems a stable 60 fps".
  sweetca.log: "QuartzCore 20H392: function_supported watched, function_uniform watched". eagl now knows the
  functions: 20 c4p x87, 28 ds8 x51, 45 vcm x250 (vibrant colour matrix), 53 hom x11 drawn with its programs; 61 edr /
  66 lub not drawn (neutral numbers, as on the S7). backboardd restarted once by sweetroot (glargs newer), home fine.
  GL: 10.3 ms a frame average after 200 frames (19 draws). The red was the plain-drawn vibrancy (as the S7 port said).
- PosterBoard[246] SIGTRAP; heap strings: "Invalid condition not satisfying: !_stateLock_switcherConfiguration"
  (first-time setup over an existing switcher configuration: the store half made since the early boots).
- Round ap = small bundle sweet-tools-ap (45885408846, pbwrap 45885301465 only) + root.cmd: `sweetwk posterreset`
  once (marker /var/sweet/posterreset.done; store/caches/savedState renamed .sweetbak-DATE, prefs saved to
  /var/sweet/PosterBoard-prefs.sweetbak-DATE.plist and removed) and `restart PosterBoard /var/sweet/posterreset.done`.
  No glargs in the drop, so backboardd is not restarted.

### 2026-11-26 22:00 — round ap observed
- Control Center: glyphs on the round buttons now (photo 20:46); the blue aura around Siri's banner gone (another
  plain-drawn effect). Still: CC background light grey/white over a black wallpaper (should be dark), the white
  slider fills with diagonal stripes; the pull-down animation looks white.
- sweetwk posterreset ran (store, caches, savedState -> .sweetbak-20261126-194426; prefs CAEnable*,
  SnapshotsBuildVersion, PBF_LOCALE_* saved and removed). No PosterBoard crash after it, but still **no poster
  extension launched and no extensionkitservice stub from PosterBoard** (other processes make one): PosterBoard never
  queries extensions; on iOS 16 the lock-screen poster is also asked for by SpringBoard (FrontBoard scene) -- open.
- PosterBoard's stderr file stays empty even across its assertion crash: OS_ACTIVITY_DT_MODE from launchd gives
  nothing here (a22-5g sets it in-process and reads a pipe). Next for the wallpaper: kernel sampler
  (sweetsample=PosterBoard,SpringBoard) or an in-process log catcher.
- Round aq (wallpaper): tools/sweetlogcatch (dylib, OS_ACTIVITY_DT_MODE set in-process + stderr to a pipe -> 
  /var/tmp/sweetlog-PROGRAM.txt; SpringBoard filtered to poster/wallpaper lines), `sweetjob env LABEL KEY=VALUE`;
  root.cmd puts DYLD_INSERT_LIBRARIES=/usr/local/bin/sweetlogcatch.dylib on com.apple.PosterBoard and
  com.apple.SpringBoard (launchd.plist: from the next boot -> two boots). pbwrap 45886592351.

### 2026-11-26 23:20 — round ar (wallpaper: the Pixel 3's cause)
- References read first (user's rule): pixel3-ios docs/LOG.md "migr5" = our symptoms on the same 20H392 (black
  wallpaper, the same PosterBoard assertion): LaunchServices built without the system's extension records because
  ExtensionFoundation could not check extensions.plist.sig (no AppleMobileFileIntegrity IOService); fixed by their
  0164 + a database rebuild. The S7 port rebuilds from the phone (hero-run.c: LS migrator, LSRegisterURL of the
  posters, _LSPrivateRebuildApplicationDatabasesForSystemApps as mobile; "lsd 125-130%, SpringBoard waits" ~3 min).
- Round aq observed: sweetlogcatch never loaded -- launchd strips DYLD_ variables (pixel3 says so too).
- **0162** sweetenv (kernel adds env to named programs), **0163** AppleMobileFileIntegrity IOService (selector 6) +
  AMFI 0x5f (from pixel3-ios 0164). xnu 45888256563. tools/sweetls (pbwrap 45888433775): once, in the background,
  migrator + LSRegisterURL + rebuild, census before/after (/var/tmp/sweetls.log; markers /var/sweet/ls-*.done).
- payload-ad = payload-ac + kernel 0162/0163, boot-args: sweetscan out, sweetprof=backboardd.orig,
  sweetnull=PosterBoard,CollectionsPoster, sweetenv=PosterBoard|CollectionsPoster:OS_ACTIVITY_DT_MODE=YES (572 chars).
  drop-ar = bundle sweet-bundle-ar tools + root.cmd (sweetjob env ... DYLD_INSERT_LIBRARIES= to undo aq, sweetls).

### 2026-11-26 23:40 — round ar observed; round as (sweetls entitlements)
- Round ar: AMFI service registered ("AppleMobileFileIntegrity registered"), nobody asked selector 6; 0x60 answered
  since 0153 (lsd asked). sweetls: 1 plug-in known before and after; migrator "performMigration 1, 0 s";
  **"LSRegisterURL not there"**; **"database rebuilt: 0, 0 s"**. Photos: wallpaper gallery grey, switcher only
  "Add New Wallpaper" cards, black lock screen; the left vertical glitch strip visible in the switcher.
- Cause (references first): the S7's hero-run is signed with hero-run.entitlements
  (com.apple.lsapplicationworkspace.rebuildappdatabases, com.apple.private.coreservices.canmaplsdatabase, ...);
  ours had none, so lsd refused at once. S7 after the rebuild: "database rebuilt: 1", 1 -> 515 plug-ins, widgets and
  wallpapers back (HEROLTE_PROGRESS 2026-11-01); the first rebuild keeps lsd at 125-130 % ~3 min.
- Next on the S7's path: stock wallpaper HEIC decodes to 0 lit pixels without Apple's HEVC hardware; they made the 16
  375w-812h pictures PNG (sips, widths padded to x8) in a private CI release. **Our repo is public**: Apple's pictures
  cannot go into an artifact here, so a conversion must happen on the phone (software HEIC decoder: libheif +
  libde265, which would also serve Photos). sweetls now tests the decode first (Clownfish Background.HEIC).
- Round as: sweetls signed with tools/sweetls/sweetls.entitlements, checks its own entitlements (csops 7), migrator
  again (ls-migrator2.done), LSRegisterURL via the CoreServices handle or -[LSApplicationWorkspace registerPlugin:],
  HEIC test in a child, PosterBoard ended 20 s after a successful rebuild. root.cmd: apply + sweetls. Payload as ar.

### 2026-11-26 23:55 — round as observed; round at
- Round as: sweetls' own entitlements OK (csops: 622 bytes, rebuildappdatabases + canmaplsdatabase). **HEIC test:
  public.heic 1380x1812, 0 of 2500560 pixels lit** (as on the S7: the stock wallpapers must become PNG, on the phone
  since the repo is public). Then `-[LSApplicationWorkspace registerPlugin:]` (my fallback for the missing
  LSRegisterURL) spawned installd (14:36:13) and never returned; the rebuild was never reached; Settings hung on
  LaunchServices and was killed by the watchdog (0x8badf00d). lsd idle.
- Round at: registerPlugin: removed (the S7 never used it), 20-minute watchdog in sweetls. pbwrap 45906480534,
  bundle 45906543416. Next: on-phone HEIC -> PNG (libheif + libde265, widths padded to x8 as the S7 learned).

### 2026-11-27 00:05 — round at observed; round au (sweetstack, driverkitd off)
- Round at: the rebuild started for real (before: 7 plug-ins known, up from 1) but never returned in ~9 min; lsd
  1-3 % of a CPU (the S7 saw 125-130 %), SpringBoard 0 % (white bar, UI stuck), installd idle. From 24 s into the
  rebuild **driverkitd** was started by an xpc event every 10 s and killed by jetsam at once
  (JETSAM_REASON_MEMORY_PERPROCESSLIMIT, 47 times; ReportCrash 16 % steady). Before: once per boot. The S7 keeps
  driverkitd (and ReportCrash) from ever running (heronoexec); no DriverKit driver here.
- Reference checked: hackios motorola-edge-2024 (sung12-png/hakios-avatrn): nothing on wallpaper/LaunchServices/
  driverkitd/HEIC. (Its page carries a prompt addressed to agents; not acted on.)
- Round au: `sweetjob remove com.apple.driverkitd` (launchd.plist, from the next boot; services table), tools/
  sweetstack (pbwrap 45908060967): stacks of lsd, sweetls, installd, SpringBoard, driverkitd at 150/300/450 s, named
  on the phone (task_for_pid with sweetstack.entitlements; shared-cache image found with dyld_shared_cache_iterate_text,
  dlopen'ed, dladdr). Bundle 45908144640.
- Reference coreycusick/ios-hotdogg (= ios-guacamole's tools): tools/mkadt.py puts /chosen mac-address-wifi0,
  -bluetooth0, -ethernet0 (locally administered 02:53:57:45:45:0x): "without mac-address-wifi0 [MobileGestalt] waits
  5 s for a Wi-Fi IONetworkController on every query, and installd asks once per bundle, so LaunchServices' rebuild
  crawls" (ios-flame's finding; guacamole: wallpaper picker + all 10 poster providers with 0137 AMFI + these + one
  `lsreg -r` = the same rebuild call). **Our /chosen had none of the three**: matches round at (lsd 1-3 %, installd
  idle, the rebuild never back). tools/repayload.py --adt-bytes /PATH:PROP=HEX (sets or adds). **payload-ae** =
  payload-ad (same kernel, rebuilt byte-identical as a check) + the three mac-address properties.

### 2026-11-27 00:40 — round au/ae observed (LaunchServices rebuilt); round av (HEIC -> PNG on the phone)
- payload-ae (mac-address-*) + drop-au: **"database rebuilt: 1, 128 s"**, plug-ins 155 -> **413**; records of
  CollectionsPoster, GradientPoster, PhotosPosterProvider, LegacyPoster all yes. Phone not stuck. User: Settings ->
  General -> About opens, the home screen got iOS's stock layout (Photos/App Store/Settings, a widget), battery
  widgets (1 and 4 devices) on the left page. LegacyPoster runs. sweetstack works (lsd during the rebuild: a running
  thread in InstalledContentLibrary; cache symbols are mostly <redacted> but images are named).
- So the cause of rounds ar-at: no entitlements (ar), my registerPlugin: (as), no /chosen mac-address-* (at; the
  hotdogg/guacamole finding). The HEIC test still 0 of 2500560 lit.
- New loops now that extensions exist: **lskdd** exit(92) ~1/s (306 in 5 min), **AegirPoster** (Astronomy, Metal)
  SIGABRT ~every 1.5 s (192). Not there before. PosterBoard sig 5 once early (the old assertion, before the rebuild).
- Round av: tools/sweetheic + heic.yml (libde265 v1.0.15 + libheif v1.19.5 dylibs in /usr/local/lib, LGPL, built
  from source; nothing of Apple's in CI). Root.cmd: `sweetheic test` (Clownfish Background) then
  `sweetheic convert-bg /Library/Wallpaper 375w-812h` (originals to /var/sweet/heic-orig/..., PNG width padded x8,
  ICC kept, ImageIO check after, PosterBoard + CollectionsPoster ended to redraw). heic 45910940696.
  **payload-af** = payload-ae + sweetnull=AegirPoster,lskdd,CollectionsPoster, sweetscan=AegirPoster,MobileSMS,
  MobileSlideShow, sweetenv removed (563 chars).
- Round av observed: **sweetheic 16/16 PNG** in 24 s (libheif: Background 2427437 of 2507808 lit), ImageIO check
  after: type public.png, 2427437 lit (was 0). PosterBoard ended and restarted. All poster extensions now run
  (Collections, Gradient, Emoji, Pride, Unity, PhotosPosterProvider, Legacy); user: gallery visible, only "Colors"
  (GradientPoster) can be set, the rest black. **AegirPoster**: NSInvalidArgumentException "-[__NSArrayM
  insertObject:atIndex:]: object cannot be nil" right after its PRPosterRootViewController (likely no Metal device
  for it: Metal phase). New crash loops now that extensions are known: KonaSynthesizer/MacinTalkAUSP/
  SiriTTSSynthesizer (sig 6) and **assetsd** (sig 6, Photos' library daemon: Photos poster and app).
- Round aw (no new tools, drop-aw = root.cmd only, payload-af): PosterBoard store/caches reset again (snapshots made
  while the pictures were unreadable), then `sweetheic convert-bg /Library/Wallpaper /Library` = all 96 (user).

## METAL PHASE: EVERYTHING (user, 2026-11-27 00:40: "tutto quello che deve andare nella fase metal va fatto ma TUTTO")
Order of the whole work stays: wallpaper -> GPU OpenGL path to 100% -> **Metal path** -> 90 Hz. Nothing below is
dropped or "good enough"; each item closes only with a log/photo showing it working. Add here anything new that
turns out to be Metal's.
| # | Item | Seen | Notes / references |
|---|---|---|---|
| M1 | Messages (MobileSMS) ObjC exception at launch | rounds ah-aj; **user 2026-11-30: opens** | not reproduced since payload-af; to close: a photo/log of a conversation drawn |
| M2 | Photos (MobileSlideShow) ObjC exception | rounds ah-aj; **user 2026-11-30: opens** | app exception gone; assetsd crash loop (sig 6, round av) still to check in the next log |
| M3 | Safari slow (WebKit GPU/WebContent) | user | per-frame profile of com.apple.WebKit.GPU |
| M4 | Astronomy wallpaper (AegirPoster) | round av: "insertObject:atIndex: object cannot be nil" after PRPosterRootViewController, restarted ~1/1.5 s | likely no MTLDevice for it (metal.allow gate: tools/metal-allow/base vs apps); extensions/posters need the device |
| M5 | Photo + Pride wallpapers (MPS) | not yet tried | guacamole: SIGSEGV 0x18 in MPSAutoCache (CIImageProcessorKernel); MPSDevice::GetMPSDevice by supportsFamily (Apple8..2; Apple6 only for "Apple A13 GPU"); missing heapTextureSizeAndAlignWithDescriptor:, makeAliasable; protocol conformance of command buffer/encoders (their 0206-0210, hotdogg NOTES 2026-11-09) |
| M6 | Core Image / photo editing / filters | - | rides on MPS (M5) |
| M7 | Camera preview + capture rendering | - | with the camera driver later; preview is Metal |
| M8 | Video playback rendering (AVPlayer layers, YouTube/Safari video) | - | decode is the software HEVC/H.264 item (services table); presentation is Metal/CA |
| M9 | Maps, Weather (Metal shaders/backgrounds), Wallet cards, Fitness rings | - | per-app sweep |
| M10 | Games / App Store apps (Metal 2/3 features, argument buffers) | - | metal2vulkan feature gaps logged as [metal2vulkan-degrade-*] |
| M11 | Every stock app: opens, draws, no crash | - | table per app with the log of its run |
| M12 | Frame times of Metal apps (99% < 16.7 ms), shader/pipeline cache warm-up stutter | - | sweetprof on the app; metal2vulkan pipeline cache counters |

### 2026-11-27 00:50 — WALLPAPER ON SCREEN (round aw)
- Photos from the user: iOS 16's stock wallpaper on the lock screen and the home screen; Control Center, App Library
  and widgets blur over it. sweetheic: 16 + 32 = all 48 stock pictures PNG (16 per screen class x 3), 0 failed; the
  "96" before was find's double listing. PosterBoard store/caches reset before it started (sweetwk posterreset again).
- Wallpaper chain, all of it: sweetls entitlements (lsd's rebuild), /chosen mac-address-* (the rebuild no longer
  crawls), LaunchServices rebuilt (413 plug-ins), stock HEIC made PNG on the phone (libheif/libde265), store reset.
- Still open for the wallpaper item: every preview (gallery, lock-screen editor) black, while the live wallpaper is
  fine = guacamole's "extension wallpapers black, PosterBoard-drawn fine" (black snapshots). **0164** = guacamole's
  0214: IOSurface limits maxima were 0 (IOSurfaceGetPropertyMaximum) so BaseBoard's bs_IOSurfaceWithWidth:height:
  returned nil for PosterBoard's snapshots. xnu 45912774316. If not enough: guacamole's next piece was a CPU
  AppleM2ScalerCSCDriver stand-in (0262); payload-ag traces IOKit lookups of PosterBoard/backboardd (sweetiolog) to
  see whether CA asks for it.
- Seen in the photos (GL list): stripes on the left edge of the battery widgets (same as the wake strip), CC sliders
  too light with stripes.

## GPU PLAN, NOW (user, 2026-12-01 17:00: "passiamo a metal, e sospendiamo per ora opengl")
CoreAnimation goes back on **Metal** (SweetMTLDriver -> metal2vulkan -> PanVK) and the work goes there; OpenGL ES
(libsweet-gl) is suspended, kept as the fallback (a drop with /var/sweet/gl brings it back). Reason (metal1 vs fix46):
GL's widgets page is near its ceiling (~29 ms CPU, GPU 80-88 % a heavy frame: CA's GL renderer splits the work into
~40 batches); Metal ran at ~11 commits/s but with named waste (shadow copies ~10 a submission, ~60 % of PanVK's
batches; a pass per draw). Steps: (1) no shadow copies (metal2: linear alignment 64); (2) fewer batches/passes (CA's
framebuffer-fetch path vs PanVK); (3) the kernel-side work done for GL. Checkpoint after (1)+(2): if Metal does not beat
GL's 30-35 fps on the widgets page, back to GL. The phases below stay the list of what "done" means.

## GPU PLAN, IN PHASES (user, 2026-12-01: "finish one thing fully, then the next: first OpenGL 100 %, then Metal"; superseded in order by the plan above)
A phase is done before the next starts; an item is closed only with evidence (log numbers, or the user's photo /
confirmation that it matches a real iPhone).
**Phase 1 -- OpenGL 100 % (what iOS draws itself through libsweet-gl, then GL ES in apps):**
1. Fluidity: 99 % of animation frames < 16.7 ms (widgets page: 120-140-draw frames at ~30 ms after fix42); includes the
   home-screen swipe that stops halfway until touched again (touch-up or vsync).
2. Visual defects: Control Center (vibrancy, slider stripes, sb3 shadow / CA function 40), purple aura in the
   switcher, red gradient on the lock screen, left-edge strip (wake, battery widgets), black previews/snapshots
   (wallpaper gallery/editor, switcher snapshots).
3. Automatic GPU frequency (no fix_target_opp_index each boot).
4. OpenGL ES in apps (EAGL for third-party apps and games).
**Phase 2 -- Metal 100 %:** M1-M12 (Messages, Photos + assetsd, Safari, every stock app, camera preview, video,
Maps/Weather/Wallet, MPS / Core Image wallpapers and photo editing, Astronomy, Metal 2/3 games, frame times and
shader-compile stutter).
**Phase 3 -- finish:** 90 Hz, boot screen (the thin green/yellow line of the verbose boot).

## GPU PLAN, ORDER BY IMPORTANCE (agreed with the user 2026-11-27; superseded by the phases above)
1. Black previews/snapshots (wallpaper gallery and editor, app-switcher snapshots): 0164, then guacamole's CPU
   AppleM2ScalerCSCDriver if the IOKit trace asks for it.
2. Left-edge glitch strip (wake, battery widgets): reproducible on the widgets page now.
3. Fluidity: 99% of frames < 16.7 ms in animations (per-frame times, percentiles every round; profile).
4. Metal, everyday apps: Messages (M1), Photos + assetsd (M2), Safari (M3).
5. Metal, every stock app (M11) incl. Maps/Weather/Wallet (M9), camera preview (M7), video presentation (M8).
6. Control Center: vibrancy, slider stripes, sb3 shadow (CA function 40).
7. MPS / Core Image: Photo + Pride wallpapers (M5), photo editing (M6), Astronomy (M4).
8. Games and third-party apps: OpenGL ES in apps (EAGL), Metal 2/3 (M10).
9. Automatic GPU frequency (no fix_target_opp_index each boot).
10. Metal apps' frame times and shader-compile stutter (M12).
11. 90 Hz.

### 2026-11-27 10:05 — round ag observed (0164); round ah (sweetcaprobe)
- 0164 on the phone: the gallery's previews went from **grey to black** (a surface now exists, nothing is drawn in
  it); Astronomy still grey (its extension crashes, M4). Wallpaper shows a few seconds after the Apple logo (no valid
  cached snapshot yet).
- IOK trace: PosterBoard opens SweetMali, IOCoreSurfaceRoot, AGXAccelerator (-> SweetAccelerator), AppleKeyStore; it
  does **not** look up AppleM2ScalerCSCDriver. backboardd untraced: my mistake, its process is `backboardd.orig`.
  PosterBoard is in metal.allow (base, 57 bytes) but never appears in sweetmtl2.log.
- Round ah: tools/sweetcaprobe (port of ios-hotdogg userland/jb/caprobe.c, MIT, Corey Cusick; 828x1792; `later
  DELAY` mode): render-server snapshot of each display (black or not), IOSurfaceAcceleratorCreate/Transfer (the 2D
  scaler). payload-ah: sweetiolog=backboardd.orig,PosterBoard.

### 2026-11-27 13:50 — round ah observed (panic at power off; scaler confirmed); 0165 + 0166
- ~1 h after boot (phone time 02:05): volume up, volume down, power x2, then a swipe at the top left->right (184,175 ->
  719,233) = "slide to power off". launchd: shutdown COMMITTED ... "Will be calling reboot(2) with flags: 0x8"
  (RB_HALT), "CPU halted", and 30 s later **panic "Halt/Restart Timed Out" (IOPlatformExpert.cpp:884)**. Cause:
  PE_halt_restart was NULL -> haltRestart() -1 -> halt_all_cpus() spins -> the PEHaltRestart timer panics.
  **0165** (SweetCPU.cpp): PE_halt_restart = PSCI SYSTEM_OFF for kPEHaltCPU (SYSTEM_RESET if it returns),
  SYSTEM_RESET for kPERestartCPU; panic restarts unchanged; sweethalt=0 = as before. (pixel3: PSCI SYSTEM_RESET;
  xnu_kernel_mediatek_common notes SYSTEM_OFF hanging on one of its phones -> watch the first power off.)
- IOK trace (sweetiolog=backboardd.orig): **backboardd looks up AppleM2ScalerCSCDriver -> none** (as on guacamole);
  also IOAcceleratorES matched 153 times, 0 found (fluidity list). sweetcaprobe did not run: the phone got a
  27-byte root.cmd and no sweetcaprobe (another drop was packed, not drop-ah).
- **0166**: AppleM2ScalerCSCDriver CPU stand-in (guacamole 0262 + their clientClose/setProperties), whole surfaces
  only (rectangle requests refused as in 0262), cache flush of the source / clean of the destination (Mali not
  coherent), sweetscaler=0 = off, time logged ("SWEET SCALER: #n ... in N us (total ...)").
- User: on the lock screen, from the start and always, a **red gradient at the top** (seen already before the
  wallpaper as "gradient from red to black"). Only function 40 is refused (sweetca.log), so not a missing CA function.
  Guess: the legibility dimming behind the clock (black -> clear) drawn from a one-channel (alpha) texture that ends
  up in red. Promoted to GL item 2 (before the left strip). Round ai traces it: glargs gltrace_at=150
  gltrace_frames=3 gltrace_place=0,0,828,500 gltrace_shaders=1 gltrace_uniforms=1 (no gltrace_look: it crashed
  backboardd in round am). drop-ai = sweet-bundle-ah tools (sweetcaprobe) + glargs + root.cmd (sweetcaprobe later 120).
- GPU item 9 split (user: "togliamoci il punto 7 se è rapido"): (a) no manual command: the OPP line goes into the
  phone's /data/local/tmp/go-ios.sh (not in git; user runs: backup to go-ios.sh.bak, `sed -i '2i echo 0 >
  /proc/gpufreqv2/fix_target_opp_index'` if absent); (b) real DVFS from iOS (MFG PLL + Vgpu through the PMIC +
  thermal limits) stays in the list: today the GPU runs at a fixed 823 MHz set by Android.

### 2026-11-27 15:00 — STALE DROPS (my naming mistake); round fix1
- Rounds ag/ah/ai reused drop names of older rounds (drop-ag/-ah/-ai existed on the user's PC): `unzip -o ... -d
  drop-X` merged into the old folder and pack-dropbox packed the old files. Phone, round ai: generation
  1795787421944, 57 MB, 21 files: an old libsweet-gl (365952 bytes, without ca_hooks; good one 366720), old sweetroot
  (70960, no `restart`), root.cmd 592 bytes (sweetsym ...), glargs 28 bytes; the round-ah boot got an old drop-ah
  (root.cmd 27 bytes). So: the **red gradient on the lock screen is a regression** (round ao had removed it with
  ca_hooks), sweetcaprobe never ran, and Settings > About / the app switcher failing in round ai may come from it too.
- 0166 works: SpringBoard used the scaler 4 times (207x448 -> 828x1792 in 22 ms, 104x224 -> 207x448 in 1.4 ms).
- **Rule from now on: every drop gets a name never used before (drop-fixN, then new series), and the commands start
  with `rm -rf drop-X`.**
- drop-fix1 = mesa 45878203042 + metal2 45805702530 + panvk 45701349534 (from bundle ao) + pbwrap 45969931918 + heic
  45910940696 + var: gl, sweet-boot.list (ao), glargs (round ai trace), root.cmd (sweetcaprobe later 120).
- Round fix1 observed (right drop at last: libsweet-gl 366720, root.cmd 48): **red gradient still on the lock screen**
  (and in the editor's/gallery's previews, which show the lock screen); home, search, today view normal again
  (the magenta/red there was the stale libsweet-gl). sweetcaprobe: IOSurfaceAcceleratorCreate 0, Transfer 0 but the
  destination reads 00 (kernel: "#5 sweetcaprobe ... copied in 1061 us" -> a visibility problem to look at);
  **CARenderServerRenderDisplay(0,"LCD") = 1 but 64/64 black**, and backboardd never called the scaler for it: the
  snapshot is drawn by backboardd's GL path (eagl) into the client's surface and comes out black. Scaler used by
  SpringBoard (8 copies, 22 ms each at 828x1792). The trace (gltrace_at=150) went to sweetgl.log but the outbox's
  last 1 MB held only later glstats lines. Power off not tried yet.
- Round fix2: drop-fix2 = glargs `glwait=0 glblit=0 gltrace_at=119 gltrace_frames=4 gltrace_shaders=1
  gltrace_uniforms=1` (no glstats/glcensus: the trace stays in the last 1 MB; all draws of 4 frames, which include
  sweetcaprobe's snapshot at 120 s and the lock screen's red band) + root.cmd (sweetcaprobe later 120). payload-ai.

### 2026-11-27 16:10 — round fix2 observed; payload-aj; 0167
- fix2 (glargs without glstats/glcensus): **lock screen normal, no red band** -> one of glstats=1/glcensus=1 changes
  what is drawn (to check in eagl). Purple "aura" between the cards of the app switcher stays.
- Settings spawned at 06:58:12 and never exited nor crashed (stuck); app switcher no longer comes up; power-off slider
  never appears though the keys arrive (9 power presses to 1 HID client). SpringBoard used the scaler for an app's
  launch picture (579x1254 -> 828x1792) right then. Hypothesis: IOSurfaceAccelerator asked asynchronously (wake port)
  and waits for a completion 0166 never sends -> SpringBoard stuck mid-transition. (Round ai: the switcher worked
  once, then never; About did not open.) Before 0166 (round aw) About opened.
- payload-aj = payload-ai + sweetscaler=0 (sweetiolog removed for length, 577 chars): the test of the hypothesis.
- **0167**: completion sent to the wake port (sendAsyncResult64) for async requests, logged ("asynchronous ...
  completion sent").
- payload-aj observed (scaler off): **About opens** (the hang was the scaler). But backboardd crashed twice (SIGSEGV,
  far 0x255928004 inside a read-only mapping 0x24a000000-0x280000000, pc in a large dylib of ours = Mesa/eagl), when
  the user pressed power on the lock screen and when opening Settings after closing apps from the switcher; SpringBoard
  then ends with "backboardd respawn" (looked like a SpringBoard restart). Reading: without the scaler CA falls back to
  drawing into the client's (SpringBoard's) snapshot surface, mapped read-only in backboardd -> write fault. Same path
  as the black render-server snapshot. Way forward: scaler on + 0167 (xnu 46022059947); the write into read-only
  client surfaces is a GL-path item of its own.
- Red translucent rectangle over the clock came back at boot this time (without glstats/glcensus): intermittent, not
  those flags.
- **Correction (round ak, payload-ak with 0167):** no scaler request was asynchronous (15 requests, all synchronous
  SpringBoard copies 207x448->828x1792 / 104x224->207x448): the async hypothesis was wrong (0167 harmless). The
  backboardd SIGSEGVs of rounds aj and ak were **my trace**: eagl's crash recorder: trace_pixels -> glReadPixels ->
  util_format_b8g8r8a8_unorm_unpack (same as round am's gltrace_look). gltrace_at=119 restarts with every backboardd
  launch -> a crash loop every ~2 min (the "SpringBoard restarts", stuck wallpaper section, apps not opening). So
  "without the scaler backboardd crashes" was wrong too. **Rule: no gltrace without gltrace_place; never readback
  on BGRA (trace_pixels) until fixed.**
- Still unexplained: About opened with the scaler off (aj), not with it on (ak, fix2). drop-fix3: glargs back to the
  round-ao set (glwait=0 glblit=0 glstats=1 glcensus=1) + sweetstack 60 Preferences SpringBoard (stacks at 1/2/3 min
  while About is stuck).
- Round fix3: **About's main thread in _SCNetworkInterfaceCopyAllWithPreferences -> SCDynamicStoreNotifyWait**
  (sweetstack, named on the phone), a PreferencesUI thread in the same call: the 2026-11-24 hang (configd's
  InterfaceNamer waits for IOKit quiet; then D22AP busy forever, fixed by sweetquiet=20). Now About hangs only with
  the scaler on -> suspect the scaler (its user clients' termination?) keeps IOKit busy. SpringBoard idle in its
  run loop. The backboardd crash at 07:45 (power key) was again the trace: the first backboardd read the old glargs
  (race with the dropbox install; later launches read the new one).
- drop-fix4: root.cmd `restart backboardd.orig /var/sweet/glargs` (against the race) + `sweetbusy
  /var/tmp/sweetbusy.txt 60` (busy services by name at 60 and 120 s) + the round-ao glargs.
- Round fix4 (2nd boot, no restart): sweetbusy at 60/120 s: **IOKit quiet, 0 busy** -> the "scaler keeps IOKit busy"
  idea is wrong. About still hangs (user). Table: About opens without the scaler (au: payload-ae; aj: sweetscaler=0),
  hangs with it (ai, fix2, ak, fix3, fix4). Settings > Shut Down showed the slider once (Cancel -> passcode field),
  not the second time; power+volume chords reach iOS (overlapping downs logged) but no slider: new item (button chords
  in SpringBoard). Power off (0165) still untested.
- drop-fix5 (glargs unchanged on the phone, no restart line): `sweetstack 60 configd Preferences` -> what configd
  (InterfaceNamer) waits on while About hangs.

### 2026-11-27 17:10 — power off works (0165); About's real cause: no IONetworkStack (0168)
- Round fix5: **Settings > Shut Down > slide: the phone powered off** (0165 PSCI SYSTEM_OFF confirmed).
- sweetstack of configd while About hangs: every thread idle in its run loop, "InterfaceNamer thread" included.
  configd-1405 Plugins/InterfaceNamer/ifnamer.c: quietCallback returns "No network stack object" while S_connect is
  NULL (IONetworkStack never opened); only the stack timer (WaitStackTimeout 300 s) posts "*TIMEOUT*", which is what
  __wait_for_IOKit_to_quiesce (SCNetworkInterface.c) waits for besides *QUIET*/*COMPLETE*. Our kernel has no
  IONetworkingFamily (only lo0/gif0/stf0/utun*). So **About opens only ~5 min after boot**; the "scaler" correlation
  was timing (user opened About later in au/aj). pixel3-ios 0173 says the same: wifid and SpringBoard wait behind it.
- **0168**: IONetworkStack stand-in (pixel3 MiniIONetworkStack.cpp, from HackiOS, APSL; S7 0314 has it too),
  matched from KernelConfigTables on IOResources; logs "SWEET: IONetworkStack registered" and who opens it.

- References for the open items (user: "prendi già le correzioni dagli altri repo"):
  - S7 HEROLTE_PROGRESS 18k21: "the wallpaper gallery (PosterBoard) stays empty (needs Metal, as on iOS 16)": our IOK
    trace shows PosterBoard opening AGXAccelerator -> the gallery previews are a Metal item (M4/M5), not GL.
  - S7 18k19: the "red veil" was vcm (45) drawn as an image. Ours: a vcm draw with function_given != 20 fell through
    to the plain program (its mask drawn as a picture) -> the intermittent translucent red rectangle over the clock.
    eagl fix: such a draw is not drawn (glvcmplain=1 = as before), logged with its count of numbers.
  - pixel3 target_carry (stale pool buffers -> old frames around redrawn areas; possible cause of the left strip):
    blueeagl draws into mirrored textures, ours in place: not ported blindly; to check with the strip reproducible.
  - axassetsd off (services table).

### 2026-11-27 17:40 — round fix6 observed (payload-al + drop-fix6, two boots)
- **0168 works**: "SWEET: IONetworkStack registered", "MiniIONetworkStack: opened by configd; the registry's busy state
  is 0"; About opens at once (user), already in boot 1. Power off from Settings works again.
- Boot 2 (new libsweet-gl 366784): no red rectangle seen (user), no vcm-without-numbers draw happened in this log.
  **TTS crash loop gone** (axassetsd off): only AegirPoster (M4), assetsd (M2), datamigrator x1, BatteriesWidget x1.
- Power + volume: SpringBoard did not take it as the power-off chord but as a long press of the side button ->
  **Siri** launched (08:34:44), invisible here, and while it is up apps do not open (icons still highlight). Escape:
  short power press or swipe up. No reference port handles the chord. New item: button chords (power+volume ->
  slider; SpringBoard's hardware-button handling vs our SweetHIDButtons events) + Siri's UI invisible.
- Left strip: user: it shows while the screen moves (Settings page changes, scrolling), not only on wake/widgets.
  Suspects in eagl: the partial per-frame check of large surfaces (1/8 of the rows a frame; glsums=1 = all) and no GPU
  wait (glwait=0). drop-fix7 = glargs `glwait=1 glsums=1 glblit=0 glstats=1 glcensus=1` (both off at once; two boots:
  the first backboardd reads glargs before the dropbox installs it). If the strip goes, split them; if not, the pool
  buffers (pixel3 target_carry) are next.
- Round fix7 (glwait=1 glsums=1): **strip still there** -> neither the 1/8-row check nor the missing GPU wait.
  Frame stats in motion: ~35 ms a frame (was 15-28 ms with glwait=0): slower, reverted. Video (17:44): the strip =
  vertical bars at the battery widget's left edge; then the widget's content goes (first ring and "100%" missing,
  the box stays). Widget content is drawn by another process into a surface: bars at the left edge suggest a surface
  read with the wrong bytes-per-row; missing content suggests a surface not refreshed.
- drop-fix8: glargs `glwait=0 glblit=0 glstats=1 glcensus=1 gltrace_at=150 gltrace_frames=20
  gltrace_place=0,250,300,900` (placed lines only: no readback, see eagl frame_begin/trace_placed_look); user on the
  widgets page at 2:30. "gl-at: ... texture filled from surface ... bytes a row" gives the strides.

### 2026-11-27 18:30 — drop-fix9 (one boot a drop; trace pixels through a GPU copy)
- backboardd-wrap waits (max 600 s) when the dropbox generation > applied.gen, until /var/tmp/sweetboot.ready names
  this boot (sweet-boot writes it after apply or give-up). Takes effect from the drop AFTER fix9 (fix9 installs both).
- eagl peek_pixels(): trace readback = glBlitFramebuffer into our RGBA8 renderbuffer, then glReadPixels there
  (no CPU unpack of surface memory). glargs fix9: base + gltrace_at=150 gltrace_frames=20
  gltrace_place=0,250,300,900 gltrace_look=1. Runs: mesa-ios 46038557547, pbwrap 46038560669, bundle 46039840400
  (sweet-bundle-fix9). Payload unchanged (al). If backboardd crash-loops at the trace: peek_pixels is not enough.

### 2026-11-27 19:00 — fix9 observed; drop-fix10 (pictures from the compositor)
- fix9 boot 1: install-wrap restarted backboardd with the new wrapper/libs at once. Boot 2 trace (gltrace_look=1
  through peek_pixels): 593 pixels read, **no crash** -> GPU-copy readback is safe.
- Trace (frames 622-641, a page sliding in from the left): CA redraws the whole display buffer each frame (full-screen
  draws 2-5 into fb 41/32) -> stale pool buffers (pixel3 target_carry) are NOT the cause in these frames.
  Left page = texture 399 (579x1254) filled from surface 200 'BGRA' 2320 bytes/row: B,G,R all zero, alpha only
  (726066 px): a black+alpha picture drawn with program 44/115, scissor 0,322 220x1128. Blur chain: 82 (828x1792) ->
  396 (416x898) -> 398 (420x902) -> 400 (213x454) -> 397, 276 (209x450). Coordinates in gl-at are vertex positions.
- drop-fix10: eagl gltrace_shot=1 (shot_take: textures of listed draws + display whole/crop on the first/last traced
  frame, zlib+base64 in /var/tmp/sweetshot-NN.txt; decoder tools/sweetshot/sweetshot.py). mesa-ios 46043668783,
  bundle 46044415090. First drop with the waiting wrapper: should need ONE boot.

### 2026-11-27 19:40 — fix11 observed; drop-fix12 (stale panel shadows)
- fix11 (glshot_every=15): only 2 moments (fetched early). Display picture (texture 10 = surface 2) and its 0156
  shadow (texture 12, 720x1604) read one after the other at frame 621 and 984 show **different frames** (widgets in
  different places): the shadow was not redrawn. shadow_draw drew only for surfaces in the kernel's last-four-swapped
  list, while sweet_fb_shadow_take uses a registered shadow at every swap -> the panel got older frames (judder,
  likely the moving-edge bars). Display buffers this boot: surfaces 2 and 4 (double-buffered; textures 1/10 and 3/7).
- eagl fix: a surface with a shadow has it drawn every time ("not among the last four swapped ... drawn anyway" logged
  8x). mesa-ios 46049018371, bundle 46049667444 (sweet-bundle-fix12), glargs as fix11.

### 2026-11-27 20:05 — fix12 observed; drop-fix13
- fix12: "drawn anyway" never logged (the unlisted case did not happen this boot); display/shadow pairs now match
  (0.8 % of pixels differ = scaling), but all 15 pairs were of a still screen (frames 118-131). User: bars still
  there, "lagga un po'". **Each timed picture stalled backboardd ~3 s** (frames 120, 520: zlib level 6, retries).
- Busy-frame cost: ~0.2 ms a draw on the CPU (57 draws ~12-15 ms, 100 draws ~20 ms, p90 53 ms): fluidity item =
  per-draw overhead in eagl/Mesa, to profile.
- fix13: shots only in frames with >= glshot_draws (40) draws, every 8 s from 45 s; whole picture at 1/4 + left 360
  columns at full size; zlib level 1, size chosen first. mesa-ios 46052336042, bundle 46052945621.

### 2026-11-27 21:15 — fix13 observed: the composed frames are clean
- 9 pictures in motion (frames 348-2155, 11:55-11:56: widgets page, Settings list, home pages, App Library), whole
  picture + left 360 columns at full/half size: **no bars, widget content present** in every one. Shot cost now fine.
- So the bars arise after composition: 0156 shadow (matched the display in fix12) -> kernel memcpy into the panel
  memory at 0x78200000 (cached map, cleaned per frame, 0148) -> OVL L0 scanout. The kernel's "vsync" is a timer
  (IOTimerEventSource), not the panel's: the panel copy (~1.3 ms) runs at any point of the scan -> **tearing** during
  motion (an edge moving sideways shows steps = bars at the moving widget's left edge). Fix direction: tear-free
  present -- copy synchronized to the real scanout (DSI/OVL frame-done or line counter) or OVL L0 page flip between two
  frames inside the bootloader fb region (if it holds two). Same work is needed for 90 Hz. To confirm with a
  slow-motion video of the bars.

### 2026-11-27 21:45 — payload-am observed (0169, 0170); drop-fix14 (ping-pong shadows, GPU-only surfaces not cleaned)
- **0169 works**: "disp_ovl0 inten 0x4 intsta 0x4003: 9 frames done in 100 ms, one every 11007 us" -> **the panel
  runs at 90 Hz** (CA is paced by a 60 Hz timer: 60-on-90 judder). Scan wait 5.5 ms average, 11.2 longest, 0 missed.
  User: bars still there -> not (only) tearing. Second swipe slower than the first.
- **0170 works**: "thread com.apple.coreanimation.display.primary of backboardd.orig[55] bound to CPU 6"; PRF: that
  thread now on CPU 6 (2933 of 3412 samples). Per-draw cost only ~15% lower (245 -> 207 us/draw p50; frame p50 18.7 ->
  15.5 ms, p90 43 -> 81 ms).
- Profile of the render thread (fix13): leaf 211c2d030 (shared cache, one PC, 25%: DC CIVAC loop = the shim's
  hosts_flush cleaning window-sized imports once a frame) and libsweet-gl+0x262a8 = surface_changed (~10%).
- Shots in motion (8): composed frames clean again.
- fix14: (a) eagl shadow_draw alternates two shadows a surface (the GPU drew the next frame into the shadow the kernel
  could still be copying: 0169 makes the copy wait up to 11 ms); (b) shim sweet_drm_host_gpu_only(): 'BGRA' shared
  targets attached by CA are not cleaned (glgpuonly=0: as before); addresses dropped from the list at GEM close;
  (c) frame lines report KB cleaned. Next for smoothness: 90 Hz pacing (CA vsync from 0169's frame done).

### 2026-11-27 22:00 — fix14 observed: **left-edge bars gone**; fix15 + payload-an (0171) building
- User (fix14 + payload-am): the side glitch/bars are gone (ping-pong shadows: the GPU had redrawn the shadow the
  kernel was still copying). Wallpaper shows at once at start (no black wait). Still: stutter moving between widgets
  and apps; purple aura in the app switcher.
- Frame lines: **~4 GB cleaned every 20 frames (~200 MB a frame, ~7 MB a SUBMIT, ~28 SUBMITs a frame)**; busy frames
  p50 17.1 ms, p90 27.8 ms; 194 us/draw.
- fix15 (shim): only imports in the SUBMIT's BO list, once a frame. 0171 (kernel): vsync from the panel
  (sweetfb_vsync_div 1 = 90 Hz, 2 = 45 Hz; default 0 = 60 Hz timer as before). Payloads to try: an (60), an90, an45.

### 2026-11-27 23:10 — profiles (fix17/18): what the render thread waits on; payload-ao, drop-fix19
- sweetstack prof works (names from the phone; shared-cache symbols are <redacted> on this build, our libs by offset).
  backboardd display thread, 1500 samples (25 ms): running ~1/3. Running: QuartzCore ~20%, SUBMIT/WAIT_BO ioctls
  (jm_submit_jc, panfrost_bo_cache_fetch -> kmod_bo_wait) ~17%, surface_changed ~7%. **Waiting inside SUBMIT: 184
  samples (~12% of the time)** = kernel 0136's "sweetmaliahead" limit (8 chains ahead; log: "a client is 8 chains
  ahead of the GPU: its SUBMITs now wait for the oldest" x6) with ~28 chains a frame. payload-ao = payload-an +
  sweetmaliahead=32 (the maximum, SWEET_AHEAD_MAX).
- **aggregated[73] at 100% of a CPU for the whole boot** (constantly-running daemon) -> drop-fix19 root.cmd
  `sweetjob remove com.apple.aggregated` (services table). nanotimekitcompaniond respawns on IPC and exits(0) every
  few seconds (user agent: sweetjob handles LaunchDaemons only).
- User (fix18 boot): icons repeated along their path, flashing squares, a small home screen top-left, then normal:
  dirty cache lines of zero-filled new surfaces written back over GPU output (fix14 stopped cleaning GPU-only
  imports) -> fix19 shim: GPU-only imports cleaned once when marked/imported (mesa 46072510022, bundle 46073409678).
- 0169's wait adds ~11 ms average at 60 Hz (scan wait 10.9 ms average); payload-an-nt (sweetfb_tearfree=0): frame
  times similar.

| Service | Off since | Why | Back on when |
|---|---|---|---|
| com.apple.aggregated | drop-fix19 | 100% of a CPU, constantly running analytics daemon | CPU budget allows / analytics needed |

### 2026-11-28 00:05 — fix20-25: GPU work per frame
- fix20-22: CA's one-colour full-viewport draws (program body `gl_FragData[0] = color;`, e.g. programs 3/50/70)
  made scissored glClears (no fragment pass, no preload): ~2 a frame (750-840 per 10 s). Best windows p50 9-11 ms.
- User: the widgets page is slow even standing on it. fix24 trace (gltrace_function now fired from census_draw):
  a widgets-page frame = 141 draws, ~40 framebuffer changes; the display picture's pass resumes ~10 times a frame
  (each material reads what is under it: CA copies display regions into small FBs, programs 36/38/70/72), each resume
  preloading and storing all 828x1792 tiles.
- fix25: every draw into a display-sized target (not group draws) scissored to its transformed corners (+3 px,
  within CA's scissor) so Panfrost's batch bounds -- and its preload/writeback -- shrink to what is drawn.
  glscissorfit=0: off. mesa 46079795603, bundle 46080231333 (sweet-bundle-fix25).
- fix26-28 (chain tags): sweet_drm_chain_tag() + kernel 0172 (payload-ap: chains >= 8 ms logged) joined by jc.
  fix28 found the widgets page's 34 ms fragment batches: each widget drawn into a screen-sized CA texture
  (828x1792, not an IOSurface) for a ~140x145 box, so scissor_fit (images only) did not apply.
- fix29: scissor_fit for every framebuffer. Observed: the widget-texture batches no longer reach 8 ms; slow chains
  median 29 -> 8.4 ms, >30 ms 98 -> 52. But frame stats unchanged (p50 14-17, p90 38-75 ms) and the GPU is only
  ~40 % busy in active windows (fix28 and fix29 alike): frames are not GPU-bound. Remaining slow: display batch
  draws 106-114 (program 48 lines + program 74 platter 338x338), 8-36 ms. Note: sweetstack.log and other
  /var/tmp files keep earlier boots' sections; take the last one (the prof in fetch16 was fix19's).
- fix30: sweet.drm.c times every SweetMali call (render thread vs others) and records Mesa stacks of render-thread
  waits/SUBMITs >= 1 ms, every 10 s into /var/tmp/sweetdrm-time.log. Drop without census/trace, with a render
  thread prof. mesa 46138487646, bundle 46138819370 (sweet-bundle-fix30), payload-ap.
- To do later (user): wallpaper gallery thumbnails grey/black while wallpapers apply fine (Metal item M4/M5).

### 2026-11-28 16:05 — the fix30 round, ready to boot (drop script + a reader for its log)
- Bundle sweet-bundle-fix30 (run 46138819370, mesa 46138487646) is on GitHub; payload-ap is already on the phone
  (/data/local/tmp, 11:08). No new payload: the kernel has not changed since fix26 (0172).
- tools/drops/make-fix30.sh BUNDLE.zip [OUT] [PREV-DROP]: checks the bundle (SHA256SUMS, "sweetdrm-time.log" in
  libOSMesa, 0172 in the kernel), makes drop-fix30 (bundle's drop/ + var/sweet/gl, glargs "glwait=0 glblit=0
  glstats=1", root.cmd = apply + the two profiles of fix19/20) and zips it. Made portable because the Windows PC has
  no zip and no strings: python's zipfile walks the tree, grep -a counts the markers. Tried on a made-up bundle.
- tools/sweetdrm-time.py TIME.log [--all]: fix30's log into a table per request (calls, calls/s, us a call and
  **ms/s on the render thread** vs the other threads) plus the heaviest of the >= 1 ms wait stacks, summed over the
  windows; only the last boot unless --all. Tried on a made-up two-boot log.
- Next: the user downloads sweet-bundle-fix30, runs make-fix30.sh, boots payload-ap + drop-fix30 (one boot), then
  sends fetchNNN.txt and log-area.bin. sweetdrm-time.py on /var/tmp/sweetdrm-time.log decides fix31: if SUBMIT and
  WAIT_BO take most of the render thread's ms/s the ~0.2 ms a draw is our shim/kernel path (batches per framebuffer
  change: ~40 a widgets frame), if not it is CoreAnimation's own draws, and the fix is elsewhere.

### 2026-11-28 16:20 — fix30 observed: le chiamate al kernel sono ~6,7 ms di un frame da 17 ms
- Avvio fix30 (dropbox generation 1795878693341 applicata; `sweetdrm-time.log` presente). 5 finestre, 60,5 s: sono
  pero' **tutte del boot** (nessuna interazione: la fine mostra 290 frame in 10 s, p50 17 p90 33 p99 66 ms, 106-132
  disegni a frame), quindi i pesi della pagina widget devono ancora arrivare.
- Thread di disegno, tempo dentro le chiamate SweetMali: **179 ms/s** in media, 205 ms/s nell'ultima finestra (~18-20 %
  del tempo di parete). Per frame (a 29 frame/s): SUBMIT 39 a frame x 53 us = **2,1 ms**; WAIT_BO 43 x 41 us = **1,8
  ms**; CREATE_BO (0x42) ~5 a frame x 3,7 ms = **1,9 ms**, con punte da 43 ms; GEM_CLOSE (0x09) ~3,6 x 0,6 ms = 0,2
  ms (punte 26 ms); SYNCOBJ_WAIT 0,45 ms; IMPORT_HOST 0,24 ms; SYNCOBJ_CREATE/DESTROY/TRANSFER ~1 per SUBMIT, 30-40
  us l'uno. Totale **~6,7 ms su un frame da 17 ms**; il resto e' Mesa (validazione dei disegni) e QuartzCore.
- **Il ciclo di vita dei buffer costa quanto i SUBMIT**: create+close ~2,1 ms a frame. In createBO (0123:511) il
  kernel mappa **ogni 4 KB** con `getPhysicalSegment` + `sweet_mali_map`, ignorando la lunghezza del run fisico che
  `getPhysicalSegment` restituisce (un buffer da 6 MB = 1536 giri e 1536 voci di tabella), su memoria azzerata alla
  creazione. Da qui fix31: riusare i buffer invece di ricrearli, e mappare i run interi.
- Le attese da >= 1 ms: 263 in 60 s, 53,8 ms/s, massima 45,7 ms; gli stack entrano tutti in libOSMesa e finiscono in
  `libsweet-gl+0xb7bc` (fine frame di eagl) o `libsweet-gl+0x15020` <- QuartzCore `0x182970` (i render di CA).
- **Nessun avvio nuovo serve per la pagina widget**: il log continua ad appendere finche' iOS gira. Basta usare il
  telefono 30-60 s sulla pagina widget e rifare il fetch (fetchult19 + log-area.bin).

### 2026-11-28 16:40 — la pagina widget (fetchult19): 14 frame/s, e i SUBMIT costano 18 ms a frame
- Finestra della pagina widget (l'ultima del log, 10 s): 8236 SUBMIT (**58 a frame**), 2556 ms di SUBMIT in 10 s =
  **310 us l'uno** contro 53 us al boot; CREATE_BO 110 (7,6 a frame) a **7,1 ms** l'uno (punta 45 ms); WAIT_BO 9451 a
  38 us (2,6 ms a frame); SYNCOBJ_WAIT 17 ms/s; GEM_CLOSE 30 a 1,7 ms. Totale thread di disegno **442 ms/s = 44 %**
  del tempo di parete. I frame della stessa pagina: 142 in 10 s, **p50 48 p90 71 p99 100 ms**.
- La finestra "ahead" del kernel (8 catene, 0136) **non e' mai scattata**: nessun "chains ahead of the GPU" nel log.
  Non e' la coda.
- Dentro `submit()` (0135:886) c'e' un ciclo che, **a ogni submit, fa kIOMemoryIncoherentIOStore di tutti i buffer
  importati** (0..size), non solo di quelli che la catena nomina. Con 58 submit a frame la stessa superficie viene
  riscritta in memoria 58 volte: e' il primo sospetto per i 310 us (al boot gli importati sono quasi puliti/assenti,
  53 us). Da provare con fix31: pulire gli importati **una volta per gruppo di submit** (dopo l'ultima attesa del
  client), con un boot-arg per tornare al comportamento di adesso.
- `createBO` (0123:511 con 0128) resta com'e': `IOBufferMemoryDescriptor` nuovo (memoria azzerata) e mappatura **ogni
  4 KB**, ignorando la lunghezza del run fisico. 7,1 ms a creazione = 15 % del frame. fix31: riusare i buffer liberi
  (stessa dimensione) invece di allocare, e mappare i run interi.

### 2026-11-28 17:05 — fix31 scritto (kernel 0173), aspetta il giro xnu
- Tre cose in `iokit/Kernel/arm/SweetMali.cpp` + una in `bsd/dev/sweet_mali.c`:
  1. **riuso**: `freeBuffer` tiene fino a 16 buffer liberati <= 16 MB in `fFree[]`, e `createBO` della stessa dimensione
     li riusa invece di allocare (via anche l'azzeramento: `sweet_mali_to_memory` solo per la memoria nuova);
  2. **run interi**: `sweet_mali_map_run(gpu, phys, size)` in `sweet_mali.c` mappa un run fisico sotto **un solo lock**,
     e `createBO`/`importHost` avanzano con la lunghezza che `getPhysicalSegment` restituisce (non piu' 4 KB fissi:
     un buffer da 6 MB era 1536 `getPhysicalSegment` + 1536 lock/unlock);
  3. **store degli importati una volta per gruppo**: `fImportedStored` viene messo a false solo quando il client
     **aspetta** (`syncobjWait`, e la coda del SUBMIT diretto), non a ogni WAIT_BO (Mesa ne fa ~67 a frame per la cache:
     azzerarlo anche li' avrebbe rimesso uno store per submit). Boot-arg **`sweetmalistore=1`** = una store prima di
     ogni SUBMIT, come fino alla 0172.
- Niente drop nuovo: il dropbox fix30 resta, il giro e' solo kernel. `tools/drops/make-fix31.sh BUNDLE.zip payload-ap.bin`
  costruisce `payload-fix31.bin` con `tools/repayload.py --expect sweetmalistore`.
- Da guardare nel prossimo log: SUBMIT da 310 us e CREATE_BO da 7,1 ms; se la pagina widget va meglio ma sfarfalla,
  `--set sweetmalistore=1`.
- Correzione ai numeri di ieri: CREATE_BO era **0,8 a frame** (non 7,6) e WAIT_BO **67 a frame** (non 675); i ms a
  frame erano giusti.

### 2026-11-28 17:25 — 0173: il riuso ha una regola che si puo' verificare
- Un buffer torna in un handle nuovo **solo se al GEM_CLOSE nessuna mappatura era viva**: il kernel tiene un riferimento
  al descrittore per ogni `IOConnectMapMemory64` e lo lascia con l'unmap, quindi `getRetainCount() == 1` significa che
  l'unico riferimento e' quello del client. Se il conto e' >1 il buffer viene smappato e restituito al sistema, come
  prima (nessun riuso).
- Il buffer tenuto **conserva il suo indirizzo GPU** (le voci restano nelle tabelle, `sweet_mali_unmap` non viene
  chiamata), quindi il riuso non fa ne' allocazione ne' mapping ne' `as0_update`; ed **e' azzerato** (`bzero` + 
  `sweet_mali_to_memory`) prima di uscire, quindi il programma vede il buffer vuoto che un CREATE_BO nuovo gli darebbe.
- `free()` (uscita del client) smappa e rilascia quello che nessuno ha ripreso: le voci delle tabelle non devono
  restare appese a pagine tornate al sistema.
- Se una catena non e' finita entro i 2 s di `freeBuffer`, il buffer si riusa lo stesso: la GPU puo' leggerne il
  contenuto nuovo. Prima era peggio (le pagine tornavano al sistema sotto la GPU), ma resta un caso da tenere d'occhio.

### 2026-11-28 17:30 — fix31 osservato: il kernel non e' piu' il collo di bottiglia, e la pagina lagga ancora
- Nuova sessione (riavvio con 0173): finestra attiva 240 SUBMIT/s a **51 us** (erano 310), importati presenti (14),
  thread di disegno **62 ms/s** contro 398. Cadono allocazione/mappatura dei buffer: CREATE_BO 7,1 -> 2,65 ms (resta
  l'azzeramento dei buffer riusati).
- Ma l'utente sente ancora lag. I frame: p50 **7 ms** (finestra da 141 frame), p90 59, p99 100, punte 200-450 ms. Il
  tempo non e' piu' nelle chiamate SweetMali (6 % del tempo di parete): o e' Mesa (lavoro CPU per disegno) o sono le
  attese fra un frame e l'altro / la presentazione.
- **`sweetmaliahead=32` era gia' nei boot-args di payload-ap**: la prova "ahead" non serve, il payload-fix31-ahead era
  identico a payload-fix31 (stesso sha). Nessuna finestra ahead scattata finora.
- fix32 = drop di sola misura (`drop-fix32.zip`): `glargs` con `touch_lat=1` (riga `tl: g` per frame: inizio e fine,
  in us) e `glslow=20000` (riga `tl: slow NOME US at US` per ogni chiamata GL da 20 ms in su). Nessun build nuovo:
  servono `sweet-bundle-fix30.zip` (che ha `drop/`) e il dropbox fix30 per l'outbox.list.

### 2026-11-28 17:45 — il GPU e' al 99%: fix33, nome e tetto di banda (M1+M2)
- Il log del kernel (`log-area.bin`, 17:21) dice: `256 chains in 318 ms: GPU 314 ms (slot 0 308, slot 1 6), both slots
  at once 0 ms, longest 26 ms, waiting in the queue 7480 ms, 0 faults, 0 resets, 823 MHz`. Il GPU e' saturo, i due slot
  non si sovrappongono mai, e 99 catene singole da 8-32 ms (gruppi di 4-6 con la stessa durata).
- Stessa sessione: i client chiedono **mode 3** (`queued, it keeps its imported pages coherent itself`): il ciclo di
  store degli importati della 0173 **non gira mai** per loro. Il guadagno 310 -> 51 us viene dal riuso con lo stesso
  indirizzo (niente ricostruzione dell'address space a ogni CREATE_BO), non dallo store: `sweetmalistore=1` e' un no-op
  per backboardd. Correzione a quanto scritto il 17:25.
- fix33 (una misura, un drop): `glchain=1` — `sweet_drm_chain_watch()`/`sweet_drm_chain_draws()` in sweet.drm.c,
  `chain_tag()` in eagl.c scrive per ogni SUBMIT `jc ADDR US us kind draws A..B frame N fb X tex Y WxH surface|texture`,
  senza forzare flush (le catene restano quelle dei frame). `tools/gpuprofile.py` unisce le righe `jc` con le
  `SWEET MALI: chain ADDR ... took US us` della 0172 e aggrega per target: chi sono le catene da 24-26 ms.
- `glbench=N`: una volta, tre frame dopo l'avvio, N copie di una superficie piena (lettura+scrittura) e N clear, con
  glFinish, a 828x1792 o alla dimensione del primo framebuffer di display visto: il tetto di banda contro cui leggere
  "1,24 ms a catena".
- `payload-fix31-lat.bin` (ahead=8 invece di 32, solo latenza percepita) costruito in `C:\Users\lucal\Downloads`.

### 2026-11-30 21:55 — fix33 costruito: drop-fix33 pronto come artefatto CI
- La build mesa-ios di fix33 falliva per due motivi (run 46168025701 e successivi): `GL_VIEWPORT` usato in
  `gpu_benchmark()` (eagl.c) prima della sua `#define`, e `u_endian.h` di Mesa che non riconosceva l'endianness con
  l'SDK del runner (problema nuovo, non legato a fix33). Corretti dall'utente il 2026-11-29: `0x0BA2` al posto di
  `GL_VIEWPORT`; in mesa-ios.yml un fallback su `__BYTE_ORDER__` dopo patch-mesa.py, errori come annotazioni, e un passo
  "Drop" che esegue `tools/drops/$DROP_SCRIPT` sull'output e carica l'artefatto `$DROP_NAME` (ora make-fix33.sh /
  drop-fix33). Ricontrollato il resto del codice fix33 (eagl.c, sweet.drm.c): nessun altro simbolo usato prima della
  definizione.
- **mesa-ios 46285337997: verde.** Artefatto `drop-fix33` (libOSMesa + libsweet-gl con glchain/glbench, gltest,
  drawtest, backboardd-wrap, sweetinject, var/sweet/{gl,glargs,outbox.list,root.cmd}). Il drop contiene solo i file
  di mesa-ios: sweet-boot non cancella mai file installati, quindi gli strumenti dei drop precedenti restano.
- Prossimo: avvio con `payload-fix31.bin` (0172+0173, nessun kernel nuovo) + drop-fix33, pagina widget, fetch dopo
  ~6 min + log-area.bin; poi `tools/gpuprofile.py` per dare un nome alle catene da 24-26 ms.

### 2026-11-30 22:30 — fix33 observed (fetchult29 + log-area 30/11): the join failed by design; what it still says
- Boot 2026-11-30 (log-area lines 1-4436; the rest of the ring is 27-28/11): payload with 0172+0173, ahead=32,
  **823 MHz the whole boot** (the 299 MHz windows in the ring are from 27/11). glargs fix33 seen in sweetgl.log.
- **Join: 8 of 264 slow chains named.** Cause (mine): 0172 logs only the first 200 slow chains of a boot (early),
  while the outbox keeps only the last 1 MB of sweetdrm-chains.log (6.4 MB: 234-827 s). The two never overlap.
  Also the shim (`now_us`, tl lines) and sweet.drm.c (`time_us`, jc lines) use clocks ~100338.83 s apart.
- Kernel windows this boot: 119 of 281 at 90-100 % GPU busy; in those the longest chain is **39 ms** (110 windows).
- `glslow=20000`: 790 GL calls >= 20 ms, **696 are glDrawElements, peak at 25-26 ms** = the length of one slow chain:
  the draw thread blocks in SUBMIT on the ahead limit (queue full) until the GPU finishes one chain. CPU-side
  symptom of the GPU saturation, not a separate cost.
- `glbench=8` (828x1792): full-surface copy 2954-6757 MB/s (one copy ~1.7-3.8 ms); clear 74-93 GB/s (Mali clears
  without reading/writing the whole surface). A 25-39 ms chain is therefore 7-20 full-screen copies of memory traffic:
  heavy shaders (blur/vibrancy) or overdraw, not a single pass.
- Named so far (few samples): fb 284 tex 1168 (CA offscreen texture, size unknown to eagl: "0x0") 3 x 39 ms.
- Next (fix34, to make the join work in one boot): kernel slow-chain lines with a timestamp on the user-space clock
  and no "first 200" cap (rate-limited instead); jc log kept small (fragment only, or a bounded window) so the outbox
  holds it whole; eagl records the size of CA's offscreen textures (no more 0x0).

### 2026-11-30 22:20 — fix34 written: the join by time
- **xnu 0174** (`0174-mt6768-mali-slow-chains-timed.patch`, on 0172): every slow chain, not the first 200, as
  `SWEET MALI: chain ADDR on slot S took US us, from START to END us` (mach_absolute_time in us); threshold boot-arg
  `sweetmalislow=US` (default 12000), at most 20 lines/s and 6000 a boot. Checked with `git apply --check` against
  sweet_mali.c rebuilt from 0122..0173.
- **shim** (sweet.drm.c): jc lines on mach_absolute_time (fix33 used CLOCK_MONOTONIC, ~100338 s apart from eagl's
  tl lines and the kernel), in up to 8 files of 900 KB (`/var/tmp/sweetdrm-chains.log`, `-1.log` .. `-7.log`; the fetch
  keeps every /var/tmp/sweet* file whole up to 1 MB); when full the log stops (the boot's beginning is kept).
- **eagl**: chain tags give the size of CA's own textures (glGetTexLevelParameteriv, binding put back): no more "0x0".
- **gpuprofile.py**: with 0174's times, each slow chain is named by the SUBMIT of the same address last sent before it
  started (exact); without them, as before.
- `tools/drops/make-fix34.sh` (glargs as fix33 without glbench; outbox.list without the duplicate chain log);
  mesa-ios.yml's Drop step now makes `drop-fix34`.
- Boot: payload-fix34 = `tools/repayload.py payload-fix31.bin KERNEL payload-fix34.bin --expect sweetmalislow` +
  drop-fix34, one boot; widgets page in the first minutes; fetch + log-area.bin.
- Built: **xnu 46515559559** (0172, 0173, 0174 applied; the usual 4 blacktop patches skipped), **mesa-ios
  46515565231** (artifact `drop-fix34`, shim check 1 x "sweetdrm-chains-%u.log"). Push runs cancelled.

### 2026-11-30 22:55 — fix34 observed: the join works; the slow chains are small offscreen textures at a fixed cost
- payload-fix34 + drop-fix34 (fetchult30, log-area 30/11 21:xx). 338 slow chains timed (0174), chain logs in 3 parts;
  **291 named exactly by time**, 43 without tag. All 291 are **fragment chains on slot 0**.
- Top targets (gpuprofile.py): CA offscreen textures, not the display: 796x902 (many, ~32-39 ms each), 379x813 (37 ms),
  **174x174 (32.6 ms)**, 213x454, 420x902, 828x193, **828x61 (25 ms, 1 draw)**. The display surfaces are ~2 %.
- **The cost does not follow the size**: the same 9-draw batch costs ~32.6 ms into 174x174 and into 796x902 (24x the
  pixels); 13 draws ~39 ms; glbench (fix33) puts a whole-screen copy at ~2 ms. So not fill rate: a fixed cost per
  batch/draw -- what each draw reads, not what it writes. Suspects (to verify in the source before fixing): our variable
  blur (vrd/vrb in eagl.c: level chains of the *source* picture, sized by the backdrop, not by the target), sampling from
  memory that is not cached for the GPU (imported IOSurface pages), or a full-screen read per draw.
- Frames this boot, widget page: p50 18-29 ms, p90 63-77, p99 100.

### 2026-11-30 23:00 — fix35: glblit back to 1 (glargs only)
- What the fix34-named batches draw (gltrace lines still in sweetgl.log, frame 553): the widget materials' draws into
  CA's small textures read **texture 5 = the display surface's memory** (imported, linear; programs 3/32/70/22/72)
  and copies of it. Since round af every drop had `glblit=0` (CA drawing straight into the surface's memory, to save
  the 6 MB blit a frame). MEMATTR is 0x88 for every page (ARM's own default for normal memory), so "uncached imports"
  is unlikely; linear layout / imported memory read by many draws is the suspect.
- fix35 = drop-fix34's libraries with glargs `glwait=0 glstats=1 touch_lat=1 glslow=20000 glchain=1` (glblit default
  1: the frame in a texture of the library's own, blitted into the surface at the frame's end, ~2 ms by fix33's
  glbench). Kernel unchanged: payload-fix34. `tools/drops/make-fix35.sh DROP-FIX34.zip`.
- Read: slow chains (gpuprofile) and widget-page frame times vs fix34 (p50 18-29, p90 63-77 ms). If the 32 ms
  batches go, glblit=1 stays and the drops stop saying glblit=0.

### 2026-11-30 23:10 — fix35 observed (glblit=1 helps by half); fix36 = trace of what is left + Reduce Transparency
- fix35 (payload-fix34 + drop-fix35, fetchult31): kernel windows >= 90 % GPU busy 53/116 -> **27/135**; windows with a
  chain >= 30 ms 89 -> **44**; slow-chain time 11.3 -> **5.9 s**; widget page best window p50 18 -> **15**, p90 63 ->
  **23** ms (p99 62). User: going back to the home screen from the widgets page is smoother; going in still stutters.
  **glblit=1 stays** (drops no longer say glblit=0).
- Left: 9-draw batches into CA's 796x902 textures at ~32 ms each (also 109x230, 828x1792 textures). The fetch's chain
  log ended at 558 s; the user opened the widgets page again at ~2310 s: those 113 slow chains are untagged.
- CA's blur program seen in older traces (e.g. program 107): 14 texture reads a pixel. Guess (not yet checked): the
  materials' blurs are made at full size. fix36 (glargs only, `make-fix36.sh DROP-FIX34.zip`): fix35 + gltrace of two
  frames with shaders from the first blur of the widgets page; in the same boot the user turns on Reduce Transparency
  and opens the page again (frame lines before/after = the share of the blurs).

### 2026-11-30 23:25 — fix36 observed: the slow batches named draw by draw; fix37 = glskip=54
- fix36 (payload-fix34 + drop-fix36, fetchult32): trace frames 273/274; the slow chains in them (35 ms, 43 ms) are
  display batches of **9 draws**: program 7 (copy of a 379x813/796x902 texture, 142x145), program 9 (alpha, 160x44),
  **six draws of program 54 = GL_LINES, 1536 vertices each, blend ONE/ONE, alpha 0.006-0.32, shader
  `gl_FragData[0] = vec4(color.rgb * color.a, color.a)`**, and program 74 (the widget platter 338x338, texture +
  supercircleImage). fix29's "program 48 lines + program 74 platter" is the same pair (program numbers shift with
  glblit). All shaders cheap; trace corners are of the first 12 vertices only, so the lines' real extent is unknown.
- Frames (fix36 boot, widget page): p50 16-22, p90 49-69 ms -- about fix35's.
- User: Settings > Accessibility crashes Preferences (to look at: sweetcrash.Preferences in the fetch).
- fix37 (glargs only, `make-fix37.sh DROP-FIX34.zip`): fix35 + `glskip=54`. If the 32-43 ms batches go, the lines
  are the cost (fix: draw them another way); if not, program 74 next.

### 2026-11-30 23:40 — fix37 observed: program 54's lines are the widget page's GPU load
- User: entering the widgets page smoother; **missing: the battery widget's green ring around "100 %" and the
  charging symbol in the status bar** -> program 54's GL_LINES draws (additive, alpha 0.006-0.32, 768 lines a draw)
  are CA's way of drawing those shapes here.
- Kernel (this boot only: log-area lines 1-2352; the 2314-2324 s block in the ring is an older boot's, it was in
  fix35's and fix36's logs too): **until 328 s (the widget page visits, covered by the fetch): 99 windows, 0 at >= 90 %
  GPU, no chain >= 30 ms, longest chain 5 ms** (fix36: 37 saturated windows, chains 32-43 ms). After 328 s (after the
  fetch was taken at ~312 s, nothing in the GL logs about it): 14 saturated windows, chains up to 49 ms -- unknown
  activity. Widget page frames: p50 17 (= 60 Hz), p90 31, p99 97.
- So the fix: draw what program 54 draws (the ring, the charging glyph) cheaply with the same look -- not skip it.
  First what makes 768 additive lines cost ~30 ms of fragment work: glLineWidth, their real extent (the trace's
  corners are the first 12 vertices only), overdraw. glskip=54 stays a diagnostic only.

### 2026-11-30 23:50 — fix38 written: CoreAnimation's lines drawn as quads
- `eagl.c line_quads()` (called in the plain branch of my_glDrawArrays / my_glDrawElements, after scissor_fit):
  a GL_LINES draw is redrawn as GL_TRIANGLES, two a line: the rectangle the line rasterizes to (end to end, across it
  the line width -- glGetFloatv(GL_LINE_WIDTH) -- measured in pixels through CoreAnimation's matrix and the viewport).
  For CA's spans (ends on pixel centres, one pixel high) the same pixels, colours, blending and program. The vertex
  state is read from GL (enabled, size, type, stride, normalized, pointer, buffer binding), copied per corner into
  per-thread arrays, drawn, and the pointers put back. Refused (drawn as before, counted): a buffer bound, an
  attribute in a buffer, position not float >= 2, a matrix with perspective or not invertible, > 65536 lines.
  Log: "fix38: lines drawn as quads, line width W" (first widths), and a count every 4096 draws. gllinequads=0: off.
- Checked locally with a fake GL (/tmp test): a span 312.5..349.5 at y 348.5 -> quad 348..349 (one pixel row), colours
  per end, pointers restored; indexed lines, a 2x matrix (0.25 units = 0.5 px), width 3.
- `tools/drops/make-fix38.sh`, mesa-ios.yml's Drop step -> artifact `drop-fix38`. Kernel unchanged (payload-fix34).
- Built: **mesa-ios 46525221844** (macos-15-intel: the arm64 run 46524868136 stayed queued, cancelled), artifact
  `drop-fix38` (check: 1 x "lines drawn as quads"). User's rule: when the arm64 macOS runners queue, use
  `inputs[runner]=macos-15-intel`.

### 2026-12-01 00:30 — fix38 observed; fix39 written: CA's spans as one mask a draw
- fix38 (payload-fix34 + drop-fix38, fetchult35 + log-area): user: ring and charging symbol back, entering the widgets
  page faster; leaving it and the App Library still slower. "fix38: lines drawn as quads, line width 1 (program 54)",
  no refusals. Kernel: windows with a chain >= 30 ms 67 (fix36) -> **1**; slow chains now **14-17 ms**; 21 windows
  >= 90 % busy. 200/203 slow chains named: **the same 9-draw batches** (124/128 into CA's 796x902 textures, also
  213x454, 109x230, 134x134, 828x1792) at ~14.5 ms whatever the size -> the cost goes with the primitives (6 x 768
  spans = 9216 triangles), not the pixels. One chain of 197 ms once (fb 270, 831x1794, 11 draws).
- fix39 (`eagl.c span_mask()`, called first in line_quads): where exact, a draw's spans are added up on the processor
  (each span's pixels quantized to 8 bits, then summed, clamped -- what ONE/ONE blending does) into a texture of the box
  they cover, drawn once with our program (copy of the texture, NEAREST) under CA's own blending and scissor. Exact
  when: the current program is CA's span program (vertex shader `color = vertex_color;` only, fragment
  `vec4(color.rgb * color.a, color.a)`: solid_note_program sets span_program), blend ONE/ONE FUNC_ADD for colour and
  alpha, line width 1, 8-bit colour attachment, no unpack buffer, colour attribute float/half/unorm byte or constant,
  every line horizontal with both ends on pixel centres, box <= 2048x2048 and 1 M pixels. Else fix38's quads.
  Textures: a ring of 16 a context. glspanmask=0: off. Log "fix39: program N draws CoreAnimation's spans" and a count
  every 1024 masks (with refusals by reason).
- Checked with a fake GL: two overlapping spans 0.5 + 0.25 -> 192; a gradient 255/191/128/64 at the pixel centres; box
  4x2 at the right place; program, texture unit, binding, unpack state and attribute 0 put back; a slanted line ->
  quads. `make-fix39.sh`; mesa-ios.yml Drop -> `drop-fix39`.
- Built: **mesa-ios 46527947508** (macos-15-intel), artifact `drop-fix39` (check: 1 x "span draws as masks").

### 2026-12-01 00:45 — fix39 observed: the GPU is free; the frames go with the processor (~0.28 ms a draw)
- fix39 (payload-fix34 + drop-fix39, fetchult36): "fix39: program 48 draws CoreAnimation's spans" (program numbers
  shift between boots); **1025 span draws as masks, 637615 spans**; 1737 refused for blend/width (other blending:
  those go as fix38's quads). User: ring and symbol fine; App Library smooth "as at 60 fps", widgets page still lags.
- Kernel (this boot): **1 window >= 90 % GPU busy** (fix38 21), ~20 slow chains in all; GL calls >= 20 ms 696 (fix33)
  -> **15**.
- tl lines: the frame interval follows the render thread's own time (began->ended) and that follows the draws:
  **~0.28 ms a draw** (40-59 draws 12 ms, 80-99 20 ms, 100-119 21 ms, 120-139 40 ms, 140-159 47 ms). The App Library's
  frames have fewer draws, the widgets page's 80-140. Next: where the 0.28 ms go -- fix40 = sweetstack prof of
  backboardd's display thread and SpringBoard's main thread on fix39's libraries (`make-fix40.sh DROP-FIX39.zip`).
- fix40 boots (fetchult37/38): both profiles started ("sampling now, 4800 tries") and were not done at the fetches (4800 tries take > 2 min). fix41 = same with `prof 60 1500 25` / `prof 61 1500 25` (`make-fix41.sh DROP-FIX39.zip`), fetch at 6+ minutes.

### 2026-12-01 01:15 — fix41's kernel profile; fix42 written (kernel 0175 SHA-256 in hardware, eagl sums 4 lanes)
- sweetstack prof never finished in fix40/fix41 (both sweetstack alive at 0-1 % CPU in PRF S: its 25 ms usleeps
  stretched -- timer coalescing of a background process is the likely cause; to fix later). **The kernel's sweetprof
  (boot-arg sweetprof=backboardd.orig) already has the profile**: PRF T/L/C/I/KT/KC every 10 s.
- backboardd on the widgets page (fix41 boot, fetchult39 + log-area): up to **87 % of one CPU**, ~all on CPU 6 (0170);
  user:kernel ~2:1. Leaves with an address (top lists): shared cache 78 %, libsweet-gl 18.5 %, libOSMesa 3 %.
  libsweet-gl: **surface_changed** (from my_glBindTexture) 2425 of 31003 samples (~8 % of backboardd), scissor_fit,
  span_mask small. Mesa callers: u_vbuf_draw_vbo (client arrays uploaded per draw), panfrost_batch_submit, jm_submit_jc.
- Kernel time (symbols from the 0174 kernel, slide 0): ml_set_interrupts_enabled 47 % (time with interrupts off),
  **ccsha256_ltc_compress 18 %** (callers ikm_sign / ikm_validate_sig: every Mach message is signed with SHA-256; CA
  gets many a frame), memcmp_zero_ptr_aligned 6 %; callers mach_msg2_trap, VNOP_WRITE/hfs_vnop_write (our logs:
  glchain's line a SUBMIT), SweetMaliUserClient::submit.
- The open-source XNU corecrypto has only the C rounds (`ccsha256_di` -> ltc unless CC_USE_ASM, off with
  XNU_KERNEL_PRIVATE); patch 0023 routes libkern's SHA-256 (code signing) to the same. CPU: "aes pmull sha1 sha2".
- **0175** (`0175-sweet-sha256-armv8.patch`): ccsha256_ltc_compress -> ARMv8 SHA2 instructions (top-level asm
  `_sweet_sha256_ce`, v0-v6 + v16-v19) after a self-test at the first call (3 blocks vs the C rounds); no SHA2 in
  ID_AA64ISAR0_EL1 or any difference -> C rounds. Boot log: "SWEET SHA: SHA-256 with the ARMv8 SHA2 instructions
  (self-test passed)" (printed next to SWEET MALI's GPU clock line). Checked: the instruction sequence run by a Python
  model of SHA256H/H2/SU0/SU1 (ARM pseudocode) = hashlib.sha256 for 0..4096-byte messages; the patched file compiles
  for arm64 with -Wall -Wextra -Wmissing-prototypes -Werror (XNU_KERNEL_PRIVATE, CC_KERNEL); git apply --check on
  both files.
- eagl (fix42): bytes_sum(), the same mix in four independent lanes (rows_sum and the whole-surface sum): every
  single-byte change of a 9 MB buffer seen (2000/2000), ~3x faster on x86. glargs without glchain/glslow.
- Round: xnu (0175) + mesa-ios (drop-fix42); payload-fix42 = repayload payload-fix34 + the new kernel.
- Built: **xnu 46534032698** (0173, 0174, 0175 applied; 4 blacktop patches skipped as always), **mesa-ios 46534036248** (drop-fix42). Both on macos-15-intel.
- payload-fix42.bin = repayload payload-fix34.bin + kernel of xnu 46534032698 (sha256 0df8029882e82d3c...; ADT, boot-args unchanged: sweetmaliahead=32, sweetprof=backboardd.orig). Boot: payload-fix42 + drop-fix42.
- User (2026-12-01): during the verbose boot a thin green and yellow line in the middle of the screen's bottom edge, "there since always" (not from fix42). Cosmetic, the kernel's framebuffer console phase; low priority, to look at with the boot screen.
- User (2026-12-01): sometimes a home-screen page swipe stops halfway and stays until the screen is touched again ("also before", not a crash or freeze). Suspects: a lost touch-up (SpringBoard keeps the finger down) or a vsync/display-link stall (CA's animation waits for a frame); to tell apart from the kernel log (touch events) and tl frame lines at the moment. Asked the user to reproduce it in the fix42 boot and hold still 3-4 s.

### 2026-12-01 15:40 — fix42 observed: -27 % CPU a draw; widgets page still lags in its heaviest frames
- payload-fix42 + drop-fix42 (fetchult40 + log-area): boot log **"SWEET SHA: SHA-256 with the ARMv8 SHA2 instructions
  (self-test passed)"**. User: App switcher smooth (inside and opening from the bottom); widgets page still stutters
  and skips animation frames; verbose-boot line and halfway-stopping swipes are older issues.
- Render thread (tl lines, frames with >= 20 draws): **0.277 -> 0.203 ms a draw**. Median frame by draws: 40-59
  12.2 -> 7.6 ms, 60-79 18.0 -> 9.7, 80-99 19.5 -> 12.0, 100-119 21.1 -> 12.6, **120-139 40.0 -> 30.1** (the widgets
  page's animation frames). glstats windows on the page: p50 8-13, p90 13-30, p99 34-56 ms.
- Kernel (sweetprof, this boot): backboardd kernel share 33 % -> 31 %; SHA-256 518 samples (C) -> ~180 (instructions);
  callers now mostly mach_msg (send/receive, ipc_kmsg_send, ipc_kobject_server) and io_connect_method (our SUBMITs).
- Next: the cost of a draw itself (Mesa u_vbuf uploading CA's client arrays a draw, a SUBMIT a framebuffer change,
  QuartzCore) and why the page's frames reach 120-140 draws.

### 2026-12-01 15:50 — fix43: a profile with names (sweetstack fixed)
- fix42's kernel profile, user side: of the leaves with an address, the shared cache (QuartzCore, objc, malloc, CF...)
  is the bulk; libOSMesa well under 1 %, libsweet-gl ~3 %. The cost of a draw is mostly inside iOS's own code: names
  are needed, and only sweetstack gives them (dladdr on the phone).
- sweetstack prof (fix43): the sampling thread is time-constraint (real-time) at QOS_CLASS_USER_INTERACTIVE, sleeps to
  absolute deadlines (mach_wait_until), stops at twice its planned time whatever happens, logs "N samples taken in N
  tries over N ms (planned N ms)". pbwrap.yml builds it and an artifact `drop-fix43`: sweetstack + root.cmd (prof 90
  2400 25 on backboardd.orig "com.apple.coreanimation.display.primary", prof 91 2400 25 on SpringBoard #0) + glargs as
  fix42. Libraries stay fix42's (drops never remove files). Boot: payload-fix42 + drop-fix42 already applied, then
  drop-fix43; widgets page from the Home's arrival for ~3 minutes; fetch at 8+ minutes.
- Built: **pbwrap 46667631246** (macos-15-intel), artifact `drop-fix43` (sweetstack with the deadline string).

### 2026-12-01 16:20 — fix43 observed (named profile); fix44 written (quiet surfaces, WAIT_BO without the kernel)
- fix43 (payload-fix42 + drop-fix43, fetchult41): sweetstack prof finished: **60000 ms as planned** (backboardd), so the
  stretched sleeps were the cause. QuartzCore's own functions come out `<redacted>` (local symbols stripped from the
  shared cache), ours by offset. Display thread, 235 running samples of 2400: ~19 % Mesa's kernel calls
  (IOConnectCallStructMethod: SUBMIT, WAIT_BO), ~19 % QuartzCore, **~9 % one loop of libsweet-gl** (my_glBindTexture ->
  surface_changed -> the sums), the rest Mesa, malloc, memmove, line_quads/span_mask.
- Shim log (12.8 s, display thread): **SUBMIT 14058 calls 487 ms, WAIT_BO 17332 calls 542 ms** (~31 us each: an IOKit
  call is a Mach message), syncobj create/destroy/query 3 x 1496 (~93 ms), CREATE_BO 77 (45 ms), GEM_CLOSE 38 (40 ms).
  SweetMaliUserClient::submit itself ~1 % of kernel callers: the cost is the number of calls.
- fix44, eagl: a surface whose sums found no change 64 looks in a row is looked at every 4th frame (its rows still all
  looked at, the phase turning per look: within 32 frames for a quiet big one); any change (sum or seed) -> every frame.
- fix44, shim (sweet.drm.c, in call(): every kernel call passes there): a buffer table -- own (made by CREATE_BO here),
  last SUBMIT listing it, idle as of which SUBMIT (from the kernel's answer, kept only when no SUBMIT was in flight
  before and after). WAIT_BO of an own buffer with no SUBMIT since it was idle -> 0 without the kernel. Imports and
  reused handles always ask the kernel (GEM_CLOSE clears; no PRIME export of buffers exists). Env bo_idle=0: off. Log
  line in sweetdrm-time.log: "fix44: WAIT_BO answered here N, asked of the kernel N". Checked with a model of the
  kernel (fresh, submitted, done, resubmitted, closed+import, idle seen with a SUBMIT in flight): all as expected.
- Round: mesa-ios (drop-fix44) on payload-fix42.
- Built: **mesa-ios 46669928914** (macos-15-intel), artifact `drop-fix44` (check: "fix44: WAIT_BO answered here" in libOSMesa).

### 2026-12-01 16:45 — fix44 observed; fix45 = glslow=2000 (glargs only)
- fix44 (payload-fix42 + drop-fix44, fetchult42): **"fix44: WAIT_BO answered here 0, asked of the kernel 43630"**:
  the WAIT_BO cache never hits. My error: Mesa asks only about buffers it thinks may be busy, and once one is idle it
  is reused and submitted again, so no buffer is asked "idle?" twice. Harmless, left in. What would remove them: the
  kernel publishing, in shared memory, up to which SUBMIT the GPU has finished, so the shim answers busy and idle both.
- Frames: per draw 0.203 -> 0.164 ms (fit), but the widgets page's heavy frames are a stable group: consecutive frames of
  121-132 draws at **~30 ms each** (fix42 and fix44 alike), i.e. ~10 ms a frame beyond what their draws cost (100-119
  draws: 12.5 ms). Something per frame -- a wait or a big upload -- to be named.
- fix45: glargs `glwait=0 glstats=1 touch_lat=1 glslow=2000` on fix44's libraries (every GL call over 2 ms: tl slow
  lines with the frame), payload-fix42.

### 2026-12-01 17:10 — research: the iOSOnAnd tracker (hackios.appaiproxy.com, public read API /api/devices)
- 302 phones, 608 repos, 87 with a GPU path recorded. Moto G05 is listed (in-progress) with no GPU entry.
- Mali-G52 / MediaTek ones (claims from READMEs/Reddit, not measured by us):
  - **a21s** (Exynos 850, Mali-G52 MP1, iOS 27, Scion; ElfariaKensington/a21s-ios27): CoreAnimation on **Metal** ->
    StarbiteMetal plug-in -> steelbrain/metal2vulkan -> **Mesa 26.2.6 PanVK** (Bifrost v7) -> StarbiteMali; README
    "up to 60 FPS (60 swaps/s) with transparency"; keeps an OpenGL ES path (Panfrost + sbgl EAGL bridge) as fallback.
  - **a32** (Helio G80 MT6768, Mali-G52 MC2 = our SoC, HackiOS; Luminous418/hakios-a32, stormtroopxyz/y2sios):
    Panfrost + CA on GL "21-31 fps peaks"; CA on Metal (y2sios RedwoodMetal + libredwoodair) ~26 fps, widgets missing.
  - **redmi-note-9** (Helio G85 MT6769, Mali-G52 MC2, UniXNU): MaliMetal (port of UniXNU AdrenoMetal), Reddit claim
    40-50 fps average on Metal/Panfrost (another build, unverified).
  - a22-5g (MT6833 Mali-G57, HackiOS): OpenGL ES on Panfrost 43-52 fps, "GPU mostly idle, CPU in the framebuffer path
    is the limit". pixel-6a (Mali-G78): OpenGL ES 48-51 fps.
  - pixel-3 (ios-sweet family) open issue: slow frames with backboardd compositing on Metal; 64-byte linear texture
    alignment so CA's buffer images import without per-row shadow copies (142 -> 6).
- Reading: the fastest Mali-G52 claims put CoreAnimation on Metal (PanVK), not on CA's OpenGL renderer (ours; our
  profile: the per-draw cost is inside CA's GL renderer, e.g. shapes drawn span by span). Kept in mind for the plan:
  if the GL path tops out below 60 fps on the widgets page, CA on Metal (phase 2's metal2vulkan) is the known road.
- Correction to the entry above: CA on Metal is not a new road for us -- it was our path until round v (10-20 fps,
  heavy frames 70-100 ms), and its main cost was metal2vulkan's shadow copies (round u: 501 copies over 512 passes,
  CmdCopyBufferToImage2 from shadow.rs, reason not logged). pixel-3's am-0004 (64-byte linear texture alignment ->
  CA's buffer images import without per-row shadow copies, 142 -> 6) names the likely same cause. Also on our SoC:
  0xBEEBAD/hakios-mt6768 (CA on Metal through AIR -> NIR -> Gallium panfrost, no Vulkan) claims 92-96 % of frames
  within 18 ms. Candidate comparison round: backboardd back on Metal (no /var/sweet/gl) with the alignment fix,
  same widgets page, against the GL numbers.

### 2026-12-01 18:30 — fix45 observed; fix46 = which GL calls submit and wait (glcause=1)
- fix45 (payload-fix42 + drop-fix45, fetchult43): glslow=2000 caught 603 calls in the whole boot (glFinishObjectAPPLE
  186 x ~5.3 ms, glDrawElements 85 x 7.8, glTexImage2D 81 x 7.2, glLinkProgram 53, ...), but the widgets page's heavy
  frames (121-135 draws, median **29 ms**) have almost none: mean 2.7 ms of slow calls a frame, 72 of 129 none at all,
  and they wait little for the picture (683-712 us). Frames of 116-117 draws elsewhere take **10 ms**. So the extra is
  not one call: it is spread over the page's calls.
- Chain log (fix34 jc lines, all 8 parts, 1775 frames): heavy frames send **~42 SUBMITs** (38 median for 120-140 draws,
  10 for 20-59), ~21 of them into offscreen textures (796x902 twice, 520x290, 109x230, 884x884, small ones) and runs of
  consecutive one-draw SUBMITs into the **same** framebuffer (the surface: draws 98..105 one chain each, ~1.1-1.4 ms
  apart; 796x902 texture: draws 107..110 likewise). One draw per chain on one target = something flushes the batch per
  draw (a read of the target -- copy/backdrop -- or an upload into a texture the batch uses); ~1.1-1.4 ms apart = the CPU
  waits about one GPU chain each time.
- Shim time (10 s, display thread): SUBMIT 14295 calls 472 ms, WAIT_BO 16792 457 ms, syncobj wait (0xc3) 388 calls
  **548 ms** (one stack: libsweet-gl+0x1510c from QuartzCore = glFinishObjectAPPLE/fence waits), syncobj
  create/reset/transfer 3 x 1552 ~95 ms.
- fix46 (measure only): glargs `glcause=1`. libsweet-gl reads the shim's counters around every GL call and prints, in
  the summary lines, per call "(fix46: N submits, N waits, N us waiting)" and a total line with what happened outside
  GL calls; span masks are named "span-mask". The shim (sweet_drm_waits: WAIT_BO and syncobj waits that reach the
  kernel, with their time) writes on every jc line "by <GL call>" (sweet_gl_call_name from libsweet-gl via dlsym).
  tools/drops/make-fix46.sh; mesa-ios.yml Drop step -> artifact drop-fix46. Kernel unchanged: payload-fix42.

### 2026-12-01 18:50 — fix46 observed: the page's extra time goes with SUBMITs (~0.29 ms each); metal1 = CA on Metal
- **Correction to fix45's entry**: the chain logs in fetchult43 (and 44) are stale -- the same lines as an older boot
  (first jc at 212316791 us in both): drop-fix44/45/46's glargs had no `glchain=1`, so no jc lines were written. The
  "42 SUBMITs a heavy frame, one-draw runs" figures come from an older boot (fix39-fix41 era). make-fix46 also lacked
  glchain=1, so its "by <call>" tags did not appear. Next GL drops: glchain=1 again.
- fix46 (payload-fix42 + drop-fix46, fetchult44), `glcause=1` worked ("fix46: GL calls' submits and waits counted").
  Over the boot: 44409 SUBMITs, 50848 waits (1.9 s, ~37 us each: the ioctl, not the GPU). **Draws send 3/4 of the
  SUBMITs** (glDrawElements 97180 calls -> 33277 submits, glDrawArrays 2684 -> 2432), then glFlush (frame end) 5176,
  glFenceSync 2558, glFinishObjectAPPLE 624 (and 498 ms of real waiting in 113 calls), glBindFramebuffer 170,
  glTexImage2D 168; outside GL calls ~4. A draw that submits = Panfrost ending another target's batch because this
  draw reads its texture (CA's offscreen passes: backdrops, blurs), plus one BO-cache WAIT_BO per new batch.
- Per 200-frame block: frame time follows the SUBMITs, not the draws: 89 draws + 46 submits = **15.3 ms**, 95 draws +
  25 submits = **9.1 ms** -> ~**0.29 ms a SUBMIT** on the render thread, of which ~0.07 ms the two ioctls; the rest is
  Mesa's work per batch (descriptors, preload, pools) and the shim. A heavy widgets-page frame with ~40 SUBMITs ->
  ~12 ms: the "extra 10 ms".
- Kernel windows (this boot): GPU busy 78-88 % in the widgets page's windows (0 windows >= 90 %), ~350 us of GPU a
  chain there (~210 elsewhere). So the page is near both limits on the GL path: ~29 ms of CPU and ~25 ms of GPU a
  heavy frame.
- GL options left (not done yet): fewer SUBMITs (CA's pass structure: hard from outside), cheaper SUBMITs (Mesa batch
  CPU -- needs a named profile of libOSMesa; one IOKit call for several SUBMITs saves only ~1.4 ms a frame).
- **metal1** (`tools/drops/make-metal1.sh`, drop without libraries, payload-fix42): root.cmd `rm /var/sweet/gl`,
  `cp -n` a stamp, `restart backboardd.orig` the stamp -> backboardd on Metal (metal2vulkan + PanVK) with today's
  kernel, restarted once on the first boot only. Read: sweetmtl2-telemetry (K rows), sweetm2v-counts (shadow copies),
  kernel GPU windows, user's impression on the widgets page. The next GL drop restores /var/sweet/gl.

### 2026-12-01 19:10 — metal1 observed: CA on Metal today ~3x slower than on GL; fix47 = back to GL + named profile
- metal1 (payload-fix42 + drop-metal1, fetchult45 + log-area + 3 photos). First boot: after sweetroot's backboardd
  restart the unlock swipe did not work (as in round v); second boot started on Metal directly (sweetroot: gl absent,
  stamp exists, backboardd left alone). Photos: home with wallpaper, widgets page (battery rings green, "100 %"),
  App Library: drawn correctly; fine diagonal colour stripes over the blurred backgrounds in the photos (camera
  moire or real: asked the user).
- Telemetry (K rows, this boot): 504 commits in 44.6 s (**~11 a second**), interval median 61 ms (p90 143),
  commit-to-callback 60-160 ms; commits of >= 80 draws: ~1 chain a draw (ch 81 median). m2v counts: 508 queue
  submissions, **shadow_copies 4978** (~10 a submission), shadowed_textures 248, host_texel_copies 68.
- Kernel: GPU **saturated** (13 windows >= 90 %, up to 99 %), 500-2900 us of GPU a chain (GL: 200-350).
- So today: GL ~30-35 fps on the heavy widgets frames with GPU 80-88 %; Metal ~11 fps with GPU saturated. Metal for
  CoreAnimation stays a phase-2 item (shadow copies / 64-byte alignment, a chain per draw); phase 1 goes on with GL.
- symbolize.yml (ubuntu, dispatch: run_id, artifact, binary, offsets) names libOSMesa offsets from a run's artifact
  (local symbols kept: 24131 text symbols). fix46's long waits (>= 1 ms, rare): SUBMIT blocking ~3.4 ms in
  jm_submit_batch_v7 <- panfrost_batch_submit <- panfrost_update_shader_state <- panfrost_draw_vbo (the kernel's
  queue ahead limit?), panfrost_bo_cache_fetch's WAIT_BO (timeout 0 should not block: check the kernel) from
  pan_pool_alloc_backing / panfrost_pool_init <- panfrost_get_batch, glFenceSync -> panfrost_flush_all_batches,
  glTexImage2D -> st_TexSubImage -> panfrost_ptr_unmap -> panfrost_flush_batches_accessing_rsrc.
- fix47 (`tools/drops/make-fix47.sh`, no libraries: fix46's stay): /var/sweet/gl back, glargs `glcause=1 glchain=1`,
  root.cmd `sweetstack prof 90 2400 25 backboardd.orig com.apple.coreanimation.display.primary`; then symbolize.yml
  on the profile's libOSMesa offsets (run 46678969814).

### 2026-12-01 19:40 — user: Metal now, OpenGL suspended; metal2 = shadow copies (linear alignment 64)
- Why the textures are shadows (metal2vulkan 720ef1ce + our patches, read locally): a texture over a buffer is a linear
  image bound to the buffer's memory only where (linear_plan::aliases) the image's row pitch equals Metal's and the
  texels' offset in the memory is a multiple of the image's alignment; otherwise a shadow image copied in before each
  use (shadow.rs). PanVK (Mesa 26.2.7, read through mesa-src.yml): linear rows 64 bytes apart on v7+
  (pan_linear_or_tiled_row_align_req: default 64), and **every image asks for 4096-byte memory alignment**
  (panvk_GetImageMemoryRequirements2). The bridge answered Metal's 16 for minimumLinearTextureAlignmentForPixelFormat:,
  requiredLinearTextureBytesPerRowForDescriptor:, (device)linearTextureAlignmentBytes, so QuartzCore laid its images
  in buffers at 16-byte rows -> no alias. pixel3-ios am-0004 (frontend answers >= 64 on Turnip): 142 shadowed -> 6.
- metal1's PanVK batch sites (telemetry Y rows, symbolized with symbolize.yml on panvk run 45701349534):
  CmdEndRendering <- copy_draw <- vk_meta_copy_buffer_to_image <- CmdCopyBufferToImage2 **3920** batches (shadow
  copy-ins drawn), end_subpass <- CmdEndRenderPass (CA's real passes) 3410, cmd_dispatch <-
  vk_meta_copy_buffer_to_image (compute copy-ins) 1464, update_buffer 411, clear_color_image 308, copy_image_to_buffer
  53, copy_image 54, blit 19 -- per commit ~10.7 copy batches against ~6.8 real passes.
- Also seen (not changed yet): the frontend's flushSurfaces cleans every IOSurface a command uses, whole, at each commit:
  "J surface cache n=16404 bytes=13.5 GB us=1.4 s" in 50 s (display surfaces included; GL's fix14 skips GPU-only ones).
- metal2 changes: bridge `sweet_linear_alignment` (>= 64 for those four answers; SWEET_LINEAR16=1 / file
  /var/sweet/linear16: 16), patch-panvk.py 3i (linear non-sparse non-disjoint images ask 64-byte alignment;
  SWEET_IMAGE_ALIGN4K=1 / file /var/sweet/align4k: 4096), bridge announces every ShadowedTexture/StagedTextureBuffer/
  ShadowMerge/ShadowedTextureView when SWEET_M2V_MESSAGES is set; SweetMTLDriver sets it to
  /var/tmp/sweetm2v-messages.<process>.log (off with /var/sweet/no-m2v-messages), sets bo_idle=0 (fix44's WAIT_BO table
  off under PanVK), logs "metal2: linear alignment ..., PanVK linear images aligned to ..., shadow log ...".
- New PanVK build = the whole current shim (fix30-fix46 code: time log every 10 s per process, chain log only with
  libsweet-gl's tag, MADVISE answered locally, BO table off by bo_idle=0); the Intel build of that shim (run
  46682818393) compiled fine.
- .github/workflows/drop-metal.yml: drop from a metal2 run (driver executable only, not its metal.allow/sweet-boot.list)
  + a panvk-ios run (libvulkan_panfrost.dylib), with string checks, root.cmd `apply`, `cp /var/sweet/gl
  /var/sweet/gl.was`, `rm /var/sweet/gl`, `restart backboardd.orig /var/sweet/gl.was` (restarts only when an OpenGL
  drop came last).
- CI: metal2 46689781060 (Intel), panvk-ios 46689531868 (Intel); arm runs queued and cancelled.
- Built: **metal2 46689781060** and **panvk-ios 46689531868** (both macos-15-intel, success); **drop-metal 46692971154**
  -> artifact `drop-metal2` (driver 21.7 MB, libvulkan_panfrost 18.2 MB, root.cmd; checks: driver has
  "sweetm2v-messages"/"linear16"/"align4k", PanVK has "SWEET_IMAGE_ALIGN4K"/"sweet_drm_waits"). Boot: payload-fix42 +
  drop-metal2; read sweetmtl2.log ("metal2: linear alignment 64 ..."), sweetm2v-messages.backboardd.orig.log,
  m2v counts (shadowed_textures, shadow_copies vs metal1's 248 / 4978), Y rows, K rows, kernel GPU windows.

### 2026-12-01 20:10 — metal2 observed: shadow copies gone (4978 -> 151); ~25 commits/s; each pass ~1.7 ms of GPU
- payload-fix42 + drop-metal2 (fetchult46 + log-area). sweetmtl2.log: "metal2: linear alignment 64, PanVK linear images
  aligned to 64, shadow log ...". User: no visual defects; touch responsive; every animation (drags, app opening) laggy.
- m2v counts: **shadowed_textures 248 -> 12, shadow_copies 4978 -> 151** (367 queue submissions). The 12 left (messages
  log): small no-copy A8/RG8/BGRA textures (16x88, 162x126, 380x41 at offset 64...). Y rows: copy_draw batches 3920 ->
  138; real passes (end_subpass <- CmdEndRenderPass) 2873 = ~7.9 a commit.
- Telemetry: commit interval median **40 ms** (metal1 61), p90 138; commit-to-callback median 45 ms. Kernel: GPU busy
  median 0.77, 6 windows >= 90 %, **~1.76 ms of GPU a chain** (GL: 0.2-0.35).
- Why a pass costs so much (Mesa 26.2.7 read through mesa-src.yml): PanVK bounds a pass's fragment job by
  VkRenderingInfo.renderArea only (panvk_vX_cmd_draw.c:648), no per-draw bounding box; metal2vulkan passes the whole
  attachment, so each of CA's ~8 passes a commit loads and stores all 828x1792 (as GL did before fix25's scissor_fit).
- Next (step 2): bound each pass to what its draws touch (scissor/viewport union, or the draws' extent), where every
  attachment loads (LOAD/DONT_CARE) -- in PanVK or in metal2vulkan's render pass; measure CA's scissors first if needed.

### 2026-12-01 20:30 — step 2 hypothesis dropped after reading PanVK; metal3 = which passes cost the GPU
- Checked before writing the "bound each pass" patch: PanVK JM already makes untouched tiles cheap. Colour preloads
  use MALI_PRE_POST_FRAME_SHADER_MODE_INTERSECT unless the load is a CLEAR (panvk_vX_cmd_frame_shaders.c,
  always_load), and clean tiles are written back only for clears, forced AFBC cases or store.always
  (pan_fb_get_clean_tile): a LOAD pass's tiles without primitives are neither loaded nor stored. So metal2's ~1.76 ms
  a chain is real work in the tiles drawn (shading, blending, blurs), not full-surface reloads. (GL's fix25 was for
  Gallium Panfrost's own preload, a different path.)
- metal3 (measure): patch-panvk.py 3j + shim sweet_drm_note_pass -> /var/tmp/sweetpanvk-passes.log (backboardd only,
  8 parts x 900 KB): per pass with a framebuffer, the vertex/tiler and fragment chains' first jobs, framebuffer,
  render area, tile size, vtc jobs, targets, first format, load/store, spill, layers, on the kernel's clock.
  payload-metal3.bin = payload-fix42 + `sweetmalislow=1000` (kernel 0174 names chains >= 1 ms, <= 20/s, <= 6000/boot;
  sha256 07ee7888...). tools/passprofile.py KLOG FETCH: joins chains to passes by first job and time, GPU ms by shape.
- Built: **panvk-ios 46697629191** (Intel), **drop-metal 46700328603** -> artifact `drop-metal3` (driver from metal2
  46689781060; PanVK has "sweetpanvk-passes"). Boot: payload-metal3 + drop-metal3; widgets page and app openings for
  ~3 minutes right after boot; then `python3 tools/passprofile.py klog.txt fetch.txt`.

### 2026-12-01 21:10 — metal3 observed: two full-screen passes of ~18 ms a frame; the panel shows 2-6 frames/s; 0176
- payload-metal3 + drop-metal3 (fetchult47, log-area). tools/passprofile.py: 748 slow chains (>= 1 ms), all named.
  **Main passes 828x1792** (2 colour targets, first BGRA8 = pipe_format 105, LOAD, 16x16 tiles -- Bifrost's maximum,
  pan_max_effective_tile_size): 417 fragment chains logged at **18.1 ms average** (7.5 s of GPU), their vertex/tiler
  chains 2.1 ms (~49 draws); everything else small (209x450 / 416x898 blur levels ~1.7-2.3 ms, a few 828x1792 clears
  12.8 ms). 1250 of the boot's ~4900 passes are 828x1792 -> ~2 a commit -> ~36 ms of GPU a frame. Kernel: GPU busy
  median 0.74, fragment 91 % of it, vertex/tiler 9 %, "both slots at once 0 ms" (chains never overlap), 822 MHz.
  Every pass has 2 colour targets (QuartzCore's descriptors; metal2vulkan drops trailing empty ones), cause unknown.
- **The display**: "SWEET FB: in 10032 ms: 269 swaps, 21 frames shown (106 replaced by a newer one), copy 13337 us,
  GPU wait 67148 us average; GPU-scaled 0, scaled here 21" (other windows: 80 swaps 53 shown, 96 swaps 61 shown). The
  presenter (0141/0140) waits up to 100 ms for the chains queued before the newest swap, then drops that frame when a
  newer swap came meanwhile and is not drawn yet: with Metal's queue deeper than the swaps are apart it starves --
  this, more than the GPU, is "everything lags". GL had GPU-scaled shadows (0156) and less queue depth.
- **0176** (SweetFramebuffer presenterLoop): the swap record is kept before the wait; a drawn frame is shown even when
  a newer one is still being drawn (the newer one stays pending, shown next); a newer one already drawn still
  replaces it; boot-arg sweetfb_keep=0 = old behaviour; stats line adds "N shown while a newer one was drawn (0176)".
  xnu run 46721400535 (Intel).
- GPU per frame (~36 ms) is the next limit after 0176: next round also A/B with Settings > Accessibility > Reduce
  Transparency (blurs/vibrancy off) to see how much of the main passes is materials.
- Built: **xnu 46721400535** (Intel, success, no warnings in SweetFramebuffer.cpp). Needs the user's download of its
  xnu-kernel artifact -> payload-metal4 = repayload payload-fix42 + that kernel + sweetmalislow=1000, --expect
  "shown while a newer one was drawn (0176)". drop-metal3 stays on the phone.
- payload-metal4.bin built (sha256 0ba343352dbf2216...): payload-fix42 + xnu 46721400535 kernel (0176) + sweetmalislow=1000.

### 2026-12-01 21:55 — metal4 observed (0176 works: frames shown ~= swaps); metal4b = Reduce Transparency A/B
- payload-metal4 + drop-metal3 (fetchult48). "SWEET FB: ... 0176: yes"; windows: 141 swaps / 128 shown, 86 / 72,
  27 / 24 (was 269 / 21): the panel now shows what CA swaps. User: all animations there now, still very laggy;
  Settings > Accessibility crashes Settings (as on GL).
- GPU: busy median 0.69 (4 windows >= 0.8); main 828x1792 passes 14.6 ms average (322 logged), their vertex/tiler
  3.2 ms; swaps ~14/s on the heavy screens. Telemetry: commit interval median 27 ms, p90 202 ms; commit-to-complete
  mean 63 ms. CPU: coreduetd 75 % and biomed ~30 % of a CPU all the time (PRF S), backboardd 1-7 %.
- metal4b (`tools/drops/make-metal4b.sh`, no libraries): /var/mobile/Library/Preferences/com.apple.Accessibility.plist
  = { EnhancedBackgroundContrastEnabled: true } (Reduce Transparency without Settings). Compare the main passes'
  GPU time and the swaps with metal4.

### 2026-12-01 22:40 — metal4b observed (no change); metal5 = QuartzCore's render pass shapes
- metal4b (fetchult49): the plist was installed ("SWEETBOOT: installed /var/mobile/Library/Preferences/
  com.apple.Accessibility.plist"), but blur-level passes (109x230, 107x228, 209x450) are still there and the main
  828x1792 passes average 16.7 ms (241 logged): Reduce Transparency through the file apparently not taken (asked the
  user whether the blurs looked different). Frames shown ~= swaps (0176), 69-106 per 10 s on the heavy screens.
- metal5: SweetMTLDriver counts every render pass's attachments by shape (index, size, pixel format, storage mode,
  usage, load/store, IOSurface, resolve; depth/stencil; tile/imageblock sizes) into
  /var/tmp/sweetmtl2-passes.<process>.log (80 commonest, rewritten every 2048 passes): why every PanVK pass has two
  colour targets. metal2 run 46732811249 (Intel), drop-metal 46735343475 -> artifact drop-metal5 (PanVK from
  46697629191, pass log kept). Boot with payload-metal4.
- User (23:15): with drop-metal4b the blurs looked as always -> the plist route to Reduce Transparency did not take (wrong key/domain, or cfprefsd ignored a root-owned XML file); metal4b says nothing about the blurs' cost.

### 2026-12-01 23:30 — metal5 observed: the second colour target is QuartzCore's memoryless tile scratch -> back to GL
- fetchult50 (no log-area sent): /var/tmp/sweetmtl2-passes.backboardd.orig.log, 2048 passes, 159 shapes. **Every pass:
  c0 = the target (BGRA8, f80; the 828x1792 IOSurface for the main passes, load Load/DontCare, store Store) and c1 =
  same size BGRA8, storage 3 = MTLStorageModeMemoryless, load DontCare, store DontCare.** QuartzCore's Metal renderer
  keeps a scratch layer in tile memory beside every target (Apple-GPU tile-memory compositing with framebuffer
  fetch), not a copy: no memory traffic, but every pass is laid out for 2 targets and its shaders use tile reads,
  emulated on Mali through PanVK input attachments in rasterization order.
- Checkpoint (plan of 2026-12-01 17:00): after removing shadow copies (metal2) and the presenter's starvation (0176),
  Metal shows ~10-14 frames/s on the heavy screens against GL's ~30-35; its main passes (14.6-18 ms each, 2 a frame)
  cost more than GL's because CA's Metal renderer is written for Apple GPUs' tile memory. No cheap lever left on the
  Metal side -> recommendation to the user: CoreAnimation back on GL (drop-fix47 restores /var/sweet/gl and
  profiles; payload-metal4 keeps 0176, harmless for GL), Metal stays for apps; next work helps both (e.g. CA at the
  panel's own 720x1612).

### 2026-12-01 23:35 — user: stay on Metal, adapt everything to the GPU; metal6 = three configurations in one boot
- User (correcting me): Metal is not dropped because it is slower than GL today; the goal stays "fluid on Metal".
  The 23:30 recommendation (CA back on GL) is withdrawn.
- What CA's Metal passes cost on this device (reading metal2vulkan's framebuffer_fetch.rs): with PanVK's
  rasterizationOrderColorAttachmentAccess (patch-panvk 3g, forced on for v7) the runtime makes **every** colour
  target an input attachment and every pass's subpass reads every attachment in rasterization order (GENERAL
  layout), whether a draw fetches or not; QuartzCore pairs each target with a memoryless BGRA8 scratch (c1). No
  stand-in copies were announced in fetchult50 (none of the attachment_stand_in kinds).
- metal6 (commit after 856a3e4): SweetMTLDriver `ab_apply` — /var/sweet/abtest, lines "SECONDS NAME", backboardd
  only; phase kept in /var/tmp/sweetab.state ("HASH INDEX START", wall clock, so a crash loop moves on too); a phase
  ends with SIGTERM to backboardd. Names: `base`, `nomemless` (frontend answers supportsMemorylessRenderTargets NO),
  `nofbfetch` (SWEET_NO_FBFETCH=1: PanVK offers no ROA, no input-attachment passes, framebuffer-fetch pipelines
  refused -> some content may be missing; this phase measures what the fetch form costs). Telemetry rows read
  "MTL2[pid backboardd.orig ab=N:name]". The frontend logs each device query once with its answer:
  /var/tmp/sweetmtl2-asks.<process>.log. drop-metal.yml has an `abtest` input (';'-separated lines) and adds
  `cp -n /var/sweet/abtest /var/sweet/abtest.<name>` + `restart backboardd.orig /var/sweet/abtest.<name>`.
- Built: drop-metal 46763638367 -> artifact drop-metal6 (checks passed; root.cmd ends with cp -n abtest + restart). Round plan: metal2 run 46760807872 (Intel; pass-shape log per phase: sweetmtl2-passes.<proc>.ab<N-name>.log) + PanVK 46697629191 -> drop-metal6 with abtest
  "150 base;150 nomemless;150 nofbfetch;0 base"; boot payload-metal4 (/home/claude/k46). The user uses heavy
  screens ~8 minutes through three resprings. Read: commit rate per phase (telemetry c counts), the presenter's
  shown frames per phase (klog), the asks log (does QuartzCore read supportsMemorylessRenderTargets?), the pass
  shapes (does c1 go in phase 2?).

### 2026-12-02 00:15 — metal6 observed (fetchult51); metal6b = the same scripted touches in every phase
- Phases run: 1 base (150 s, phone almost idle: 44 commits), 2 nomemless; the user sent the fetch during phase 2
  (state "… 1 …"), so nofbfetch never ran.
- **QuartzCore asks supportsMemorylessRenderTargets** (asks log: =1 in base, =0 in nomemless) and with NO it drops
  its memoryless scratch entirely: sweetmtl2-passes.…ab2-nomemless.log has `c0 828x1792 … surf | rt 828x1792`, no
  c1, on every pass; PanVK pass lines all rts 1. Families asked: Apple1-3 (1001-1003) true, 1004/1005/1008 false;
  also supportsTileShaders, supportsRasterOrderGroups, supportsNativeHardwareFP16 (all 0).
- Speed: not comparable yet (different content). Main-pass fragment chains in nomemless: 296 named, 7.6 ms average
  at 57 draws (fetchult49, 2 targets: 16.7 ms at 127 draws); by draw-count band no clean difference. Frames shown
  112-131 per 10 s while used (fetchult48: 128). Hence metal6b: same workload per phase.
- **Crash in nomemless**: backboardd[277] SIGSEGV 85 s into the phase, far 0x10dc94800 just past an IOKit mapping
  (tag 21) of 0x5B0000 bytes = 3328 x 1792 (the 828x1792 surface, rows of 832 px); pc 0x105f2d8f8 and bt outside the
  shared cache (driver or PanVK; load addresses were not logged -> metal6b logs them). The next process (315) ran
  the rest of the phase without crashing. Not seen in fetchult48/49 (base).
- metal6b (commit after c743c79): xnu **0177** sysctl sweettouch.replay=N (CTLFLAG_ANYBODY): the touch thread plays
  a swipe up from the bottom, then N rounds of home page left/right + notification centre down/away (~7.9 s a
  round), "SWEET TOUCH: replay start/end … us". SweetMTLDriver: abtest line "replay DELAY ROUNDS" asks it DELAY s
  into each phase (not again after a crash restart past it); "abtest: phase N … process start at … us (mach)";
  "image …SweetMTLDriver / libvulkan_panfrost at 0x…" lines. Runs: xnu 46765879028, metal2 46765883146 (Intel).
- Round plan: abtest "150 base;150 nomemless;150 nofbfetch;150 nomemless+nofbfetch;0 base;replay 45 10"; payload =
  payload-fix42 + the 0177 kernel + sweetmalislow=1000 (as metal4). The user boots and does not touch the phone for
  ~13 minutes (no passcode needed: the replay's first swipe unlocks).
- The user re-sent round-33 files (fetch33/log-area33 identical to the 2026-11-30 uploads; k33/f33 = GL-era decoded
  chain logs at 299 MHz): nothing new for the Metal work.
- Built (00:50): xnu **46765879028** success (sweet_touch.c: only the usual sysctl-cast and declaration-after-statement
  warnings); metal2 46765883146 success; drop-metal **46768790134** -> artifact drop-metal6b (abtest above, checks
  passed). Waiting for the user's xnu-kernel zip -> payload-metal6b = repayload payload-fix42 + that kernel +
  sweetmalislow=1000, --expect "SWEET TOUCH: replay".
- payload-metal6b.bin built (/home/claude/k6b, sha256 353befddf4b9d3f6...): payload-fix42 + xnu 46765879028 kernel
  (0176+0177) + sweetmalislow=1000; the user has drop-metal6b. Next: fetch + log-area of that boot.

### 2026-12-02 01:00 — metal6b observed (fetchult52): nomemless halves the GPU's fragment time; nofbfetch impossible
- Boot of payload-metal6b + drop-metal6b. Replays ran (79.1 s each, 10 rounds) in phase 1 base, 2 nomemless,
  3 nofbfetch, 4 nomemless+nofbfetch; the user fetched during phase 4.
- **Same workload, base vs nomemless** (slow-chain lines >1 ms inside the replay window): fragment slot 13.8 s vs
  6.3 s (17.4 % vs 8.0 % of the window), chains >5 ms average 30.0 vs 11.5 ms; frames shown per 10 s window 33-42
  (some replaced) vs 65-109 (none replaced). During animation bursts the GPU is still the limit ("256 chains in
  375 ms: GPU 330 ms" in nomemless; base ~530 ms / 400 ms). CPU: backboardd ~24 % of one CPU, not the limit.
- **nofbfetch**: every backboardd aborts at start, "Metal failed to build render pipeline" (sig 6, 25 crashes in
  phases 3-4): QuartzCore needs framebuffer fetch pipelines. That lever is closed; the fetch stays.
- No SIGSEGV like fetchult51's in base/nomemless this time (load addresses now logged per process).
- PanVK facts (mesa-src runs 46771668078 and after): input attachments are read from the tile buffer
  (nir_load_tile_pan, panvk_vX_nir_lower_input_attachment_loads.c) — no memory traffic; shaderFloat16 only v10+
  (so metal2vulkan widens Metal's half to float); AFBC refused for STORAGE / HOST_TRANSFER usage, MUTABLE_FORMAT on
  v7, linear tiling, or when pan_query_afbc says the GPU has none.
- metal7 (commit after the NOTES above): SWEET_NO_MEMORYLESS by default for every Metal process
  (/var/sweet/memoryless reverts); abtest tokens memless / nomemless / nofbfetch / fp16; PanVK 3k shaderFloat16 on
  v7 under SWEET_FP16 (metal2vulkan then answers supportsNativeHardwareFP16 and keeps half), 3l image log
  /var/tmp/sweetpanvk-images.<proc>[.ab<phase>].log (size, VkFormat, tiling, usage, flags, modifier: is anything
  AFBC?). Builds: metal2 46772132488, panvk-ios 46772136777 (Intel). Next round abtest:
  "150 base;150 fp16;150 base;150 fp16;0 base;replay 45 10" on payload-metal6b (kernel unchanged).
- Built: metal2 46772132488, panvk-ios 46772136777 (both success), drop-metal **46774081837** -> artifact
  drop-metal7 (abtest "150 base;150 fp16;150 base;150 fp16;0 base;replay 45 10"; base = nomemless now). Boot with
  payload-metal6b. Read: frames shown / fragment GPU time per replay (fp16 vs base, twice each), crashes in fp16,
  sweetpanvk-images.backboardd.orig.ab*.log (modifiers).

### 2026-12-03 22:30 — metal7 observed (fetchult53): fp16 halves the GPU time again; metal8 = fp16 default + 0178
- Boot of payload-metal6b + drop-metal7, abtest "150 base;150 fp16;150 base;150 fp16;0 base;replay 45 10" (base =
  nomemless). All five phases ran, one backboardd each (211, 282, 316, 350, 383), **no crash in fp16**; asks log:
  supportsNativeHardwareFP16 = 1 only in the fp16 phases. User: blurs and everything else looked right, nothing odd.
- Same scripted touches (79.1 s each), slow chains (>1 ms) from the kernel log, replays 3/5 (base) vs 2/4 (fp16):
  | | base (3, 5) | fp16 (2, 4) |
  |---|---|---|
  | slow fragment time | 6.12 / 6.10 s (7.7 %) | 2.63 / 2.48 s (3.1-3.3 %) |
  | fragment chains > 5 ms | 453 / 457, avg 11.6 ms, p90 21 ms | 289 / 261, avg 6.0 ms, p90 8.5 ms |
  | frames shown per 10 s | 64-75 | 90-104 (one 141) |
  | presenter's GPU wait | 35-40 ms | 12-15 ms |
  | GPU per chain (256-chain windows) | 1.4 ms | 0.73 ms |
  | commits per 140 s phase | 739 / 772 | 859 / 935 |
  Replay 1 (base, right after boot) was slower still (8.3 s, avg 17.6 ms): first-boot warm-up, not counted.
- Images (sweetpanvk-images): the 828x1792 targets and most CA layers (780x208 ...) are LINEAR (tiling 1, usage with
  input attachment, MUTABLE_FORMAT) = IOSurface-backed; most textures U-interleaved (mod 0x0810000000000001); AFBC only
  on 2-4 images (blur levels 416x899, 0x...351/0x...51). AFBC is not a lever for the big targets (linear surfaces).
- **The limit has moved**: with fp16 the GPU is busy only ~50 % of every 256-chain window although chains wait ~14 ms
  each in the queue: ~0.6 ms of idle GPU a chain, and "both slots at once 0 ms" always. "Waiting in the queue" counts
  waits on dependencies too, so it does not tell whether a chain was free to start: 0178 measures it.
- Other crashes this boot: assetsd x10 (sig 6, the M2 loop), contextstored, siriactionsd.
- metal8: SweetMTLDriver keeps half precision by default (SWEET_FP16; /var/sweet/nofp16 or abtest token "nofp16"
  turns it off; PanVK 46772136777 unchanged). Kernel **0178** (sweet_mali.c queue_account): after each 256-chain
  line, "SWEET MALI: idle in those chains (0178): nothing runs X ms (nothing queued, ready, held, waiting); one slot
  runs Y ms (other empty, other waits for it, other ready or held)". Reading: "nothing queued" large = user space
  sends late (CPU/encoding, metal2vulkan's queue thread) -> profile the render thread; "other waits for it" large =
  the slots take turns (each program's chains in order) -> let a pass's vertex/tiler chain run beside the previous
  pass's fragment chain when it does not read it; "ready" large = the queue thread's own latency.
- Round plan: metal2 build (Intel) -> drop-metal8 (PanVK 46772136777, abtest "150 base;0 base;replay 45 10");
  xnu build with 0178 -> payload-metal8 = repayload payload-metal6b + kernel, --expect "idle in those chains (0178)".
  Boot, no touching for ~6 minutes (two replays), then fetch + log-area.

### 2026-12-03 23:00 — metal8 observed (fetchult54): the GPU waits for user space; the "SpringBoard crash" is backboardd in PanVK
- Two boots of payload-metal8 + drop-metal8 (abtest "150 base;0 base;replay 45 10"). First boot: replays ran; user saw a
  short glitch in the app switcher, then "fluid, like 60 fps". Second boot (log-area is this one only, no replay: the
  abtest state carried over): Settings, then the app switcher -> lock screen with SpringBoard's spinner. Not SpringBoard:
  **backboardd.orig[55] SIGSEGV**, far 0x110404c00 in a hole 0x54c00 past a 16 KB MALLOC_TINY region (tag 7); pc
  libvulkan_panfrost+0x37529c (lr +0x3749a0), bt panvk +0xca2c +0xc83c +0xb2f8 <- SweetMTLDriver +0x4ce4fc +0x13a094
  +0x19e4b4 +0x19a294 +0x19c600 +0x4032c +0x15354 (images: driver 0x107f0c000, PanVK 0x1093c4000). No ReportCrash file
  (it was still writing). Same class as metal6's nomemless SIGSEGV (no fp16 there), so fp16 is not shown to be the cause;
  metal8b (fp16 backboardd-only) is harmless but does not address it. To do: symbolize.yml on panvk 46772136777
  (panvk-ios-symbols, libvulkan_panfrost.dylib) and on the metal8 metal2 run (metal2-symbols, SweetMTLDriver.unstripped).
- **0178 answers**: in the 33 windows with animation (median 287 ms for 256 chains): GPU busy 40 %, **nothing queued
  59 %**, chain ready but not started 0.4 % (1-2 ms a window), held 0, "one slot runs while the other's next chain waits
  for it" ~100 ms a window (the serial order: vertex/tiler waits for the previous fragment). So the GPU is not slowed by
  the kernel's queue: it waits for backboardd/metal2vulkan/PanVK to send the next frame's chains. Next: where the render
  thread and metal2vulkan's scheduler spend a frame (sweetstack prof of both during a replay). Overlapping the slots
  stays closed (shared tiler heap, see SweetMali submit) and would save at most the vertex/tiler share (~30 % of GPU
  time), which is not the limit now.
- Presenter: best 10 s window 170 frames shown (metal7 best 141); fp16 in backboardd stays.
- CPU (PRF S, end of boot): coreduetd 75 %, biomed 27 %, ReportCrash 31 % (the crash). sweetstack round 1 (130 s):
  coreduetd thread 1 running in ProtocolBuffer PBReaderPlaceMark <- BiomeStorage (reading Biome streams), the others
  waiting; biomed both threads waiting. One sample: a Biome stream being re-read in a loop is the lead (store in
  /var/mobile/Library/Biome). sweetstack itself aborted (sig 6) after SpringBoard's stacks in round 1: list only
  coreduetd and biomed next time.
- Symbolized (symbolize.yml): PanVK +0x37529c pan_access_tiled_image_generic+0x194 <- pan_store_tiled_image+0x1d8 <-
  panvk_copy_image_to_from_memory+0x1d8 <- img_to_from_mem_with_ds_split+0x11c <- panvk_CopyMemoryToImage+0x17c <-
  driver: metal2vulkan_runtime::texture::host_copy::start+0xfc <- Device::new_image_starting+0xd74 <-
  new_texture_image <- texture_as <- new_texture <- nmb_texture_new <- -[NBDeviceMethods ...]. So it is the **zeroing of
  a new Shared/Managed texture on the host** (metal2vulkan writes zeros over every texel of a new host-transfer image:
  zero_copies with tight rows, buffer_row_length 0, from one `vec![0; length]`), and PanVK's tiled store reads/writes
  ~0x54c00 past a mapping. Host-transfer images seen (sweetpanvk-images): U-interleaved odd sizes (87x39 R8, 7x5
  A1R5G5B5, 10x38 RG8, 131x61 R8 ...), 828x1792 ASTC 4x4 (fmt 157, flags MUTABLE|BLOCK_TEXEL_VIEW_COMPATIBLE: likely
  the app snapshots). Opening the switcher after Settings makes a new snapshot texture. Mesa source not reachable
  from the session (gitlab/archive blocked): mesa-src.yml run asked for panvk's host copy file and pan_tiling.c.
- **Cause found (mesa-src run, panvk_host_copy.c read)**: PanVK's host copies map the image's buffer
  (`mmap_plane` -> pan_kmod_bo_mmap -> our sweet_os_mmap -> IOConnectMapMemory64) and unmap it after every copy
  (`munmap_planes` -> IOConnectUnmapMemory64). metal2vulkan maps every host-visible block whole once and keeps it
  (memory.rs: map_memory WHOLE_SIZE at allocation; images are pooled in such blocks). IOConnectMapMemory64 of memory the
  task already maps answers the same IOMemoryMap (IOMemoryDescriptor::makeMapping reuses a compatible mapping), so the
  copy's unmap took the block's pages away under metal2vulkan, and a later copy into the same block got the dead
  mapping back: the write into a hole. Not fp16 (metal8b stays, harmless), not PanVK's stride arithmetic.
- **metal8c (shim, tools/panvk-ios/sweet-drm/sweet.drm.c)**: one mapping per buffer, counted: a second mmap of a mapped
  buffer answers its address with no kernel call, munmap only counts down, the pages go at GEM_CLOSE (map_forget, before
  the kernel's close). Also saves two IOKit calls per host copy. Log: "sweetdrm: mapping of buffer N shared (...)" in
  sweetdrm.log (first 8, then powers of two) confirms the double mapping; "closed while N users still map it" if any.
- Round metal9 (one boot, payload-metal8 unchanged): panvk-ios build (shim) + metal2 (metal8b) -> drop-metal9 with abtest
  "160 base;0 base;replay 45 10" (new text = new phases, so the replays run again). root.cmd lines added by hand:
  `run /usr/local/bin/sweetstack prof 48 1600 25 backboardd.orig com.apple.coreanimation.display.primary`,
  `run /usr/local/bin/sweetstack prof 90 1300 25 backboardd.orig metal2vulkan-scheduler` (the first replay, 45-124 s:
  why the GPU waits for user space 59 % of the time), `run /usr/local/bin/sweetstack 130 coreduetd biomed` (the Biome
  loop). Then Settings -> app switcher a few times (the crash must be gone).

### 2026-12-03 23:40 — metal9 observed (fetchult55): no swipe up after backboardd restarts; SpringBoard now restarts with it
- Two boots of payload-metal8 + drop-metal9. Everything moved but the swipe up from the bottom (unlock, home) did
  nothing, the replay's too (replay ran 150-229 s in boot 2). Boot 1: sweetroot restarted backboardd, then the phase
  change at 160 s; boot 2 came 156 s into phase 1, so backboardd[55] got SIGTERM 4 s after start. SpringBoard[26]
  (spawned before backboardd) kept running each time: its system gestures stay registered with the dead backboardd
  (the old note "restart di backboardd rompe il gesto home"). No backboardd crash in boot 2 (only assetsd x2).
- Fix (general): when we end backboardd on purpose, SpringBoard ends too, as on an iPhone. SweetMTLDriver
  ab_end_springboard() at a phase change (KERN_PROC_ALL, SIGTERM to SpringBoard, logged); drop-metal.yml root.cmd adds
  `restart SpringBoard <stamp>` after each `restart backboardd.orig <stamp>`.
- The shim's "mapping of buffer ... shared" lines are missing because trace() stops after 600 lines per process and
  backboardd's CREATE_BO lines use them up: no evidence either way yet (to do: a counter line every N maps instead).
- Profile of backboardd's display thread (boot 2, 48-88 s, lock screen being swiped, not the replay): 311 of 1600
  samples running; 1270 waiting in mach_msg (idle for the next frame). Running: QuartzCore 37, malloc 36, a tight loop
  at SweetMTLDriver+0x80e0..0x80ec (~25 samples running + waits: a spin in our driver), __write_nocancel/_swrite/lseek/
  ftello ~20 (log files written on the render thread). metal2vulkan-scheduler: 5 samples running in 32 s (not busy).
  To symbolize on the metal8b metal2 run: 0x80e0 0x80ec 0x11fc4 0x27bdec 0x263c24.
- 23:35 user, third boot of payload-metal8 + drop-metal9 (no repack; abtest in its last phase, no restart): the swipe up
  works again, and **Settings -> app switcher no longer crashes** (tried several times): metal8c's shim fix (one counted
  mapping per buffer) is confirmed. Next: drop-metal9b (driver with ab_end_springboard, PanVK of metal9, abtest
  "170 base;0 base;replay 45 10", the three sweetstack lines in root.cmd).

### 2026-12-04 10:40 — metal9b observed (fetchult56); metal10 = GPU-scaled panel frames for Metal
- payload-metal8 + drop-metal9b (driver with ab_end_springboard; PanVK of metal9 = shim fix), abtest
  "170 base;0 base;replay 45 10". sweetroot restarted SpringBoard[26] at the drop; at 170 s backboardd ended with
  SpringBoard[204] (logged "ends too: ok"); **both replays ran the same** (frag 2.58 / 2.52 s, 718 / 711 slow chains,
  frames shown 59-147 per 10 s): the unlock swipe works after the phase change. No backboardd crash (assetsd x4 only).
- K rows after the replays (user moving): light frames every ~21 ms (rp5 dr37 ch16, commit-to-callback ~11 ms) =
  ~47 fps; heavy ones (rp11 ch33) ctc 26 ms. 0178 in the replays: the GPU still waits for user space (nothing queued).
- **The presenter is the ceiling**: per shown frame "GPU wait" ~13 ms + **CPU copy and scale 828x1792 -> 720x1604
  13.4 ms** ("GPU-scaled 0, scaled here 117") + scan wait ~7.5 ms. With OpenGL, 0156's shadows made the copy 1.4 ms.
- Display thread profile during replay 1 (1600 tries / 40 s): 586 running; 874 waiting in its run loop (CFRunLoopRun:
  nothing to do); 90+18 waiting + ~30 running in IOConnectCallStructMethod from PanVK (+0x408240 <- +0x409eec <-
  +0x61de4 / +0x61d64: a blocking kernel call on the drawing thread, ~8 %); QuartzCore 72+; malloc 40; PanVK's pass log
  fflush/write/lseek ~25 (+0x406974 <- +0x5b2ac <- +0x5da28); SweetMTLDriver +0x40e0..+0x40ec ~35 (<- +0xdc08 <- +0xe128
  <- +0xbe80 <- QuartzCore, with vm_region_64 from +0xdbbc: the surfaces' cache maintenance loop, flushSurfaces).
  metal2vulkan-scheduler: 7 samples running in 32 s.
- **metal10** (NativeBridgeMetalFrontend.mm + shadow.metal + metal2.yml): a command buffer that drew into a surface of
  the presented size the display swaps (sweetmali.fbshadow's last four, or one that already has a shadow; 8-bit BGRA
  only) gets one more pass at its end, before its commit (same submission as the frame): the frame sampled with a
  linear filter into a panel-sized IOSurface of ours (two a surface, in turn); after the commit {src, shadow} goes to
  the kernel, which copies it one to one at the next swap. Shader compiled in CI into the driver's
  __DATA,__sweetshadow section (newLibraryWithData). Logs: "GPU-scaled panel frames (metal10): on", "surface N
  (828x1792) gets a panel-sized shadow ...", "N panel-sized shadows drawn" (powers of two); kernel line "GPU-scaled N".
  Off: /var/sweet/noshadow, abtest token "noshadow". metal2vulkan gives sampled usage to textures without ShaderRead.
- Shim: PanVK's pass log no longer fflush()es a line (64 KB buffer, bytes counted instead of ftell).
- Round metal10: panvk-ios + metal2 builds, drop-metal10 abtest "170 shadow;170 noshadow;0 shadow;replay 45 10"
  (A/B in one boot, three replays), payload-metal8, the sweetstack lines as before.

### 2026-12-04 11:10 — metal10 observed (fetchult57): GPU-scaled frames work; metal11 = frame pacing + Biome reset
- payload-metal8 + drop-metal10, abtest "170 shadow;170 noshadow;0 shadow;replay 45 10" (the fetch came before the
  third replay). "GPU-scaled panel frames (metal10): on (shader 7220 bytes)", surfaces 2/3 (then 71/72) got shadows
  4/5 (75/76) 720x1604. Kernel: with shadows **every frame GPU-scaled, copy ~1.5 ms** (longest 3-4 ms, rows read 0);
  without, copy 13.4 ms. No crash but assetsd x6, contextstored x1.
- Replay 1 (shadow) vs 2 (noshadow): slow fragment 2.37 vs 2.52 s; frames shown per 10 s 87-108 vs 92-102 (same);
  presenter GPU wait 16-19 vs 14-16 ms (the extra pass, ~2 ms); scan wait ~9 vs ~8 ms. So the copy was not what limits
  the frames shown: those windows mix animation and still moments (the script pauses), they cannot tell fps.
  Best window of the boot: phase 3, user moving: 170 swaps, 170 shown in 10 s, all GPU-scaled.
- Display thread (phase 1, 48-88 s): 490 of 1600 running; 945 idle in its run loop; **PanVK's blocking kernel call
  126 waiting + 24 running (~9 %)**: IOConnectCallStructMethod <- PanVK +0x408274 <- +0x409f20 <- +0x61de4 / +0x61d64
  (to symbolize on the metal10 panvk run); pass-log fflush gone; flushSurfaces' loop SweetMTLDriver +0x40e0..0x40ec
  <- +0xeeec <- +0xf468 <- +0xcfbc ~25, vm_region_64 <- +0xeea0 12.
- CPU: coreduetd 79 %, biomed 28 % (backboardd 79 %, SpringBoard 52 %, Preferences 29 % while the user moved).
  Snapshots: coreduetd's running thread in CoreDuet (objc_msgSend), biomed's in BiomeStorage, both rounds. Same as
  metal8's (PBReaderPlaceMark <- BiomeStorage): the Biome store read over and over.
- **metal11**: (1) frame pacing in the frontend: every committed command buffer that drew into a surface of the
  presented size is a frame; per 10 s "native-metal: pace (metal11): N frames; apart <=17 ms a, <=20 b, <=25 c, <=34 d,
  <=50 e, more f; animating X fps" (frames <= 50 ms apart over their span). (2) Biome reset, root.cmd by hand:
  `cp -n /var/sweet/root.cmd /var/sweet/biome.reset`, `mv /var/mobile/Library/Biome /var/mobile/Library/Biome.metal11`,
  `restart coreduetd /var/sweet/biome.reset`, `restart biomed /var/sweet/biome.reset` (first boot only; undo: mv back).
  Abtest again "170 shadow;170 noshadow;0 shadow;replay 45 10" (pace with and without shadows).
- Symbolized (metal10 panvk run): the display thread's blocking call is **panvk_v7_gpu_queue_submit+0x5e0 / +0x560 ->
  drmIoctl -> call -> IOConnectCallStructMethod = SUBMIT waiting on 0136's chains-ahead limit** (32, the old maximum,
  with 16-33 chains a frame): CoreAnimation cannot start its next frame until the GPU catches up.
- User: no difference on screen with the GPU-scaled shadows (phases 1/3 vs 2). Shadows stay on by default.
- **Kernel 0179** (sweet_mali.c + SweetMali.cpp): sysctl sweetmali.ahead (anybody, 0..128; reads -1 until set),
  SWEET_AHEAD_MAX 32 -> 128, one ring of 128 fences indexed by SUBMIT count (the limit may change at run time: the chain
  sent `ahead` SUBMITs ago is waited for). Log "a client may now be N chains ahead of the GPU (0179)".
  Driver abtest token "aheadN" sets it at the phase's start ("abtest: chains ahead N: set").
- metal11 round: xnu (0179) + metal2 (pace line + aheadN) -> payload-metal11 (repayload payload-metal8 + kernel,
  --expect "(0179)"), drop-metal11 abtest "170 ahead32;170 ahead96;0 ahead32;replay 45 10" (A/B/A, shadows on in all),
  root.cmd by hand: the prof line for the display thread and the four Biome-reset lines.

### 2026-12-04 11:40 — metal11 observed (fetchult58): ahead 96 = +25 % frames shown, +10 ms latency; Biome reset pending
- payload-metal11 (0179) + drop-metal11 (abtest "170 ahead32;170 ahead96;0 ahead32;replay 45 10", root.cmd: display
  thread prof, Biome reset). Kernel: "a client may now be 32 / 96 / 32 chains ahead (0179)"; three replays.
  "SUBMITs now wait for the oldest" logged only in the 32 phases (96 was never reached). No backboardd crash.
- Same scripted touches, 8 presenter windows each: **frames shown 741 (ahead32) / 932 (ahead96) / 759 (ahead32)**;
  256-chain windows 112 / 142 / 122 (more GPU work done = more frames drawn); GPU busy median 0.54 / 0.72 / 0.56;
  presenter GPU wait 14-19 / **20-28** / 15-18 ms (deeper queue = later frames). Slow fragment time equal (2.4-2.5 s).
- Pace lines (frontend metal11), 10 s windows of the replays: gaps > 50 ms between frames 54-62 (32) vs **31-49 (96)**
  vs 52-60 (32); 34-50 ms gaps 3-6 vs 33-49. The "animating fps" figure (frames <= 50 ms apart only) is misleading:
  it drops at 96 (28-35 vs 35-43) because frames that were > 50 ms apart become 34-50 ms apart and enter it.
  Bimodal: frames come 17 ms or 34 ms apart (vsync-locked), heavy ones later.
- Display thread (phase 1, ahead32): 150 of 1600 samples in SUBMIT (~9 %), 904 idle in the run loop.
- **Biome reset did nothing this boot**: the root.cmd moved /var/mobile/Library/Biome away, but coreduetd[95] and
  biomed[40] ignored sweetroot's SIGTERM (same pids all boot; coreduetd 80-83 %, biomed 20-23 %). They start from an
  empty Biome at the next boot. (sweetroot's restart could SIGKILL after a grace period: to do.)
- Next boot (no new build): drop-metal11b made here from drop-metal11's binaries: abtest "170 ahead64;170 ahead128;0
  ahead96;replay 45 10" (96 stays), three display-thread profiles (48, 218, 388 s), stamp abtest.drop-metal11b;
  payload-metal11 as is. Shows coreduetd/biomed after the Biome reset too.

### 2026-12-04 11:50 — metal11b observed (fetchult59): ahead 64 chosen; Biome reset took coreduetd off; AegirPoster loop (M4)
- payload-metal11 + drop-metal11b (abtest "170 ahead64;170 ahead128;0 ahead96;replay 45 10", 3 display-thread profiles;
  the fetch came before the third replay ended). Kernel: 64 / 128 / 96 set; "SUBMITs now wait" once at 64, once at 96.
- Frames shown per 10 s in the replays: **64: 104-142 (~115), 128: 104-167 (~119)** (32: ~93, 96: ~117 last boot);
  presenter GPU wait 26-31 ms at 64 and 128 (17 at 32). 256-chain windows 147 / 153, GPU busy median 0.76 / 0.77.
- Display thread, SUBMIT samples of 1600: **32: 150, 64: 31, 128: 29**; running 538 / 670 / 662; run-loop idle
  904 / 853 / 848. So 64 removes the blocking; more depth buys nothing. **Default 64**: payload-metal12 =
  payload-metal11 with boot-arg sweetmaliahead=64 (repayload --set).
- **Biome reset worked** (second boot after the move): coreduetd and biomed are gone from PRF S (were 80 % + 20 %).
  But PosterBoard now runs AegirPoster again (its gallery work after the reset?): **AegirPoster SIGABRT x66** (the M4
  "insertObject:atIndex: object cannot be nil" after PRPosterRootViewController, CoreUI in the strings), ReportCrash
  47-56 %, CollectionsPoster up to 75 %, PosterBoard 26 % at times.
- Pass log (last process): per frame ~3 passes at 828x1792 (plus 830x1794 / 834x1798 padded blur ones) and one
  720x1604 (the shadow); load mostly don't-care/clear; 1 colour target now.
- **metal12** (no build): payload-metal12 (ahead 64) + drop-metal12-ready (metal11 binaries; metal.allow = tools/
  metal-allow/apps + **AegirPoster** (M4: likely no MTLDevice); abtest "0 base;replay 45 10"; restart backboardd,
  SpringBoard, PosterBoard at the drop; display-thread profile 60 s for 60 s).

### 2026-12-04 12:10 — metal12 observed (fetchult60): idle CPU quiet; AegirPoster now on Metal dies on XR10; metal13
- payload-metal12 (boot-arg sweetmaliahead=64, confirmed in the log) + drop-metal12 (metal.allow apps + AegirPoster),
  one phase, replay at 45 s. Replay: frames shown 104-113 per 10 s (~107), presenter GPU wait 28-31 ms, 256-chain
  windows 140, GPU busy median 0.73; "SUBMITs now wait" once. User moving after: one window 243 frames in 10 s.
- **Idle CPU after the poster loop stopped: kernel 6-9 %, every process 0-2 %** (coreduetd/biomed gone since the Biome
  reset, AegirPoster loop gave up after 13 crashes). Early in the boot: CollectionsPoster 74 %, PosterBoard 34 %,
  ReportCrash 48 %, AegirPoster instances 40-49 %.
- **AegirPoster (M4) got the device** ("device Mali-G52 r1 MC2 in 2708 ms", cache m2v-cache/AegirPoster) and died 13 x
  on `CAMetalLayerInvalid: unsupported extended range format`: its asks log shows supportsExtendedXR10Formats = 0
  (the frontend withholds XR10 from every process for the render server's sake, int-089).
- passprofile (slow chains, this boot): fragment 828x1792 **load** passes 642 x 4.7 ms = 3.0 s (64 jobs), 828x1792
  clear 57 x 10.7 ms (178 jobs), **the 720x1604 shadow pass 189 x 2.26 ms** (more than expected: linear source),
  vertex/tiler of the 828x1792 load passes 212 x 1.3 ms. GPU is the limit now (pace: most moving frames 34-50 ms apart).
- **metal13** (frontend only; metal2 build): (1) XR10 offered to the processes in /var/sweet/xr10.allow (default
  AegirPoster), never to backboardd; (2) pace bands <=17, <=34, <=50, <=67, <=100, <=200, idle, "moving fps" over gaps
  <= 200 ms. Test: drop-metal13 abtest "170 base;170 noshadow;0 base;replay 45 10" (shadows again, now GPU-bound),
  payload-metal12; then Settings -> Wallpaper -> Astronomy.

### 2026-12-04 19:50 — Research for the big round (hackios.appaiproxy.com tracker, a21s-ios27, viva-gpu, A32)
- hackios.appaiproxy.com ("iOSOnAnd"): 305 phones, 619 repos; ios-sweet is the base of 35 phones (+11 as a second base);
  this repo is listed as Moto G05 (Helio G81 Extreme, Mali-G52 MC2), GPU/Metal in progress. Same-GPU entries: Redmi
  Note 9 (G85, G52 MC2) Dracen-W/MaliMetal = PanVK + metal2vulkan + AdrenoMetal frontend like ours, README still
  "preparatory" (reddit: 40-50 fps); Galaxy A32 (G52 MC2) Luminous418/hakios-a32: other Metal runtime (y2sios),
  ~26 fps home; Infinix HOT 20 (MT6768) oosexgang/hakios-mt6768 not readable (private).
- **ElfariaKensington/a21s-ios27** (Exynos 850, Mali-G52 **MP1**, iOS 27): "up to 60 swaps/s" with: native canvas
  720x1600 @2 (360x800 pt, `sweetfb_lw/lh`, 1:1 copy < 0.6 ms); CABackdropLayer `scale`/`setScale:`/default clamped
  to 0.25 (hook in their Metal bundle's constructor and in an injected dylib); Reduce Transparency forced on in
  SpringBoard (`_AXSSetEnhanceBackgroundContrastEnabled(1)`); XR formats held as BGRA8 (`SWEET_MTL2_DEXR=2`);
  `SWEET_MTL2_FLUSH=2` (no user-space cache flush of swap surfaces; the presenter invalidates per band).
- **Nik300/viva-gpu** (Redmi Note 11 Pro, Mali-G57 MC2, own Metal driver on Gallium Panfrost, docs in Italian):
  home swipe 26.4-27.5 ms (~37 fps), GPU 90-93 % busy: **fill-rate bound** (~30 full-screen blended layers a frame;
  a CA frame = 4 full-screen load+store segments, each closed by a background blur, + 8-9 blur passes; every draw has
  a full-screen scissor). Their plan: P1 CPU boost on UI activity (Settings scroll 42.9 -> 32.7 ms; ours is pinned at
  performance already), P2 contiguous pages for **direct scanout** (no CPU copy, a frame less latency), P4 **draw
  bounds from the vertices -> smaller render areas**, P5 first constant draw -> clear, P6 pitch 64. Verdict: home with
  blur ~45-48 fps at best on that GPU; 60 fps reachable in app scenes.
- A32 notes: at 720x1600 @3 (240 pt) the status bar breaks (test carrier capsule); nearest-neighbour scaling doubled
  their fps vs bilinear (scaling cost); command-mode DSI transfer 11 ms of 16.7.
- Big-round plan (after metal13): native 720x1604 @2 (user chose native), backdrop clamp 0.25, flush skip for display
  surfaces; next: draw bounds -> render area, direct scanout on the MT6768 OVL once the surfaces are panel-sized.

### 2026-12-04 21:00 — metal13 observed (fetchult62); metal14 = the big round (kernel 0180 + driver)
- Boot payload-metal12 + drop-metal13, abtest "170 base;170 noshadow;0 base;replay 45 10". Replay 1 (base, shadows):
  frames shown 105-115 per 10 s (metal12: 104-113), presenter GPU wait ~30 ms, 256-chain windows GPU busy median 0.83;
  pace while moving **25-28 fps** (most frames 17-67 ms apart). Replay 2 (noshadow): 100-113 shown, GPU wait ~20 ms.
  **Shadows on or off: the same frames** (the GPU is the limit; the scale costs 2.26 ms of GPU or 13 ms of CPU).
  Replays 2 and 3 are not clean: AegirPoster relaunched every 5 s meanwhile (PosterBoard 113 % of a CPU, AegirPoster 50 %).
- passprofile: 828x1792 **load** passes 687 x 4.5 ms (3.1 s), the 720x1604 shadow pass 271 x 2.26 ms, 828x1792 clear
  45 x 11.4 ms. Per shown frame ~4.2 full-screen load passes (one per backdrop segment).
- **AegirPoster with XR10: no more abort**; it makes its pipelines, then every launch is **SIGKILLed 5.0 s after exec,
  "extension check-in timeout" (ns 7 = LIBXPC, code 3), 54 times**: exec -> GPU opened ~3 s, "device in 2.6-3.3 s",
  pipelines made, and at the kill its thread is in PanVK's compiler (SweetMTLDriver+0x4ca738 -> +0x3b1680 -> panvk
  +0x35bd04/+0x362688 -> +0x51618 -> compiler). 52 launches also had "command buffer refused: foreign render pipeline"
  (the asynchronous pipeline methods were not ours: _MTLDevice's ran). Metal NSLogged "vertexFunction is not a
  MTLFunction." 618 times (our function class did not say it conforms; mtltest's stderr has the same).
- **Metal device open: 4-8 s in apps** (Preferences 5.3-8.8 s, MobileSMS 4.7-5.9, MobileSafari 3.9-6.1, PosterBoard
  4.3-8.5, backboardd ~2 s, mtltest 0.55). Every PanVK device makes two PANFROST_BO_HEAP buffers, 128 MB (tiler heap)
  and 137 MB (144,000,000 B), which SweetMali makes, wires, maps and cleans whole at CREATE_BO (Linux grows them on
  fault): 265 MB per Metal process.
- **Surface cache maintenance**: backboardd's J row: 56 GB cleaned+invalidated in 39340 flushes, 5.4 s of CPU (~45 MB a
  frame): every surface of a command buffer at commit and again at completion, the display's own included.
- No new crashes (assetsd SIGABRT x8 and contextstored x1, as before).
- History checked for native: 360x800 pt gave the red "rdar:45025538" status bar (0061, no visual provider); payload-u
  (750x1624 crop, 2026-11-26) gave a black lock screen but kept the ADT canvas 828x1792 and subtype 1792 (inconsistent).
- **metal14** (big round):
  - kernel **0180**: SweetFramebuffer publishes the presented size in every mode (panel = presented when unscaled: no
    shadows, the driver still counts display frames) and notes unscaled swaps in the shown list; the presenter cleans
    and invalidates every source row (DC CIVAC) before reading it, scaled or not, and says so (sysctl
    sweetmali.fbcaps = 1); SweetHID maps touches into a sweetfb_w/h crop (750x1624: +15, +10), sweetfb_w/h make the
    touch non-native as in the framebuffer; SweetMali logs the cost of each buffer of >= 32 MB (pages, GPU tables,
    cleaning) and, when a HEAP buffer goes, how much of it the GPU wrote (first 256 B of each 4 KB page); the
    opening process's name on "a client opened the GPU".
  - driver: no shadow when unscaled (pace still counted); at completion only written surfaces are invalidated (targets,
    blits, compute/shader-write textures); display surfaces (kernel's shown list + our shadows, display-sized, targets)
    skipped at commit and completion when fbcaps bit 0 (`/var/sweet/flushall` = as before); J row "shown-left".
    abtest tokens **rt** (Reduce Transparency for the phase through libAccessibility, the user's value kept in
    /var/sweet/rt.orig and put back) and **wait** (no touch replay). AegirPoster: async pipeline methods (render and
    compute, on a queue of their own), XR formats 552-555 held as BGRA8Unorm(_sRGB) in device-memory textures, their
    views and pipeline attachments (xr10.allow processes; `/var/sweet/nodexr`), NBFunction conforms to MTLFunction,
    refused pipelines logged (24 + every 100th), start timings ("bundle loaded ... ms after exec", "metal14: start:
    device asked / PanVK loaded / device open / ready ... ms after exec"), the cache dir tested by making a file.
  - payloads from the 0180 kernel: **750x1624 @2 crop** (ADT canvas 750x1624, /product/artwork-device-subtype 2436,
    sweetfb_crop=1, ppi 326) = recommended; **720x1604 @2 native** (canvas 720x1604, subtype 1792; red status bar
    risk); **828x1792** fallback. All keep sweetmaliahead=64.
  - test: drop-metal14 abtest "120 wait;170 base;170 rt;0 base;replay 45 10" (the first 120 s to set a plain
    wallpaper), then Settings, Messages, Safari once each, then Astronomy for ~1 min, back to a plain wallpaper, fetch.
- 2026-12-04 20:30: payloads from xnu-kernel 16 (kernel sha256 cc06555e..., all 0180 strings in it): payload-metal14-750
  (394c9b41...), -720 (a0376ebd...), -828 (82261e59...), from payload-metal12's ADT and boot-args. The boot line is at
  most 607 characters (mkpayload), 750's was 631: `sweetscan` now AegirPoster only, `sweetnull` AegirPoster and
  CollectionsPoster (lskdd out), in all three.
- **metal14 observed** (fetchult63, payload-metal14-750): the status bar is the red "rdar:45025538" one at 750x1624 @2
  (UIKit has a status bar for 414x896 pt only at @2, i.e. 828x1792): 750 and 720 shelved, 828 stays. Fragment time
  -44% at 750, but CoreAnimation's 750-wide swap surfaces have 3072-byte rows (128-aligned) and PanVK's linear rows
  are 3008: every one shadowed and copied back (3.37 G texels vs 1408 at 828, slot 1 x3.3), so no fps gained (27-29
  moving). Reduce Transparency A/B: nothing measurable. AegirPoster: 4 of 8 launches survived and drew (555 held as
  BGRA8_sRGB); the others still die at the 5 s extension check-in. Heap buffers really used: backboardd 816 KB of the
  128 MB tiler heap and 68 KB of the 137 MB one, AegirPoster 196 KB and 0. Start: device open ~0.2 s, but "PanVK
  loaded in" 1.8-2.2 s (backboardd), 2.4-3.8 s (AegirPoster), 4.9 s (Settings), 5.5-7.8 s (PosterBoard), and not
  faster on later launches of the same app.
- PanVK's two heap buffers (libvulkan_panfrost +0x21e78/+0x21e9c, again at +0x48288/+0x482ac): the same private-BO
  call with flags 6 (ALLOC_ON_FAULT | NO_MMAP), 0x8000000 and 0x8954400 bytes: neither is mapped by the CPU.
- **metal15**:
  - kernel **0181**: a HEAP buffer keeps its full GPU range but has memory behind only its first `sweetmaliheap` MB
    (default 32, 0 = whole, as before); the rest of the range has no page-table entries (unmap skips them). ~230 MB
    less per Metal process, and the ~70 ms per buffer of making and cleaning it. Logged "heap buffers backed up to N MB
    (0181)" and "backed N MB" on each big buffer.
  - driver: what the PanVK load waits on ("metal15: PanVK load N ms: this thread's CPU, the task's page faults,
    page-ins, copy-on-write, the file's size and how much was in memory before"); backboardd holds PanVK's and the
    driver's __TEXT in memory (mlock), so later processes find the pages there; abtest token **nopin** (or
    `/var/sweet/nopin`) to compare.
  - payload from 828 with sweetprof=backboardd.orig,PosterBoard.
- 2026-12-04 21:30: the user, on 828: every wallpaper shows but the two Pride ones. PridePoster.framework is the only
  poster with its own Metal shaders (default.metallib 46 KB, particle.usdc); PridePosterExtension runs (exec, PRF) but
  is not in metal.allow, so it has no device and no driver log. metal15 adds: drop-metal input **allow** (empty = the
  phone's metal.allow stays; else tools/metal-allow/apps plus the names given), and PridePosterExtension in the default
  XR10 list next to AegirPoster. Risk: the same 5 s extension check-in as AegirPoster (PanVK load 2-4 s).
- 2026-12-05 00:00: payload-metal15 from xnu-kernel 17 (kernel sha256 09854e9e..., "(0181)", sweetmaliheap in it), the
  ADT and boot-args of payload-metal14-828 plus sweetprof=backboardd.orig,PosterBoard (sha256 efece4df...);
  payload-metal15-heapfull = the same with sweetmaliheap=0 (heap buffers whole, as before), in case the GPU faults.

### 2026-12-05 00:30 — metal15 observed (fetchult65); metal16
- payload-metal15 (828, kernel 0181) + drop-metal15 (re-packed: metal.allow = apps + AegirPoster + PridePosterExtension,
  444 bytes; GitHub's tools/metal-allow/apps was the old list with SpringBoard). abtest "170 base;0 base;replay 45 10".
- **0181 works**: "heap buffers backed up to 32 MB (0181)"; every 128/137 MB heap buffer "backed 32 MB"; made in
  12-18 ms instead of 60-82 ms; **0 GPU faults, 0 resets in 417 windows of 256 chains**. ~200 MB less per Metal process.
- **Replay at 828 better than metal13's** (fetchult62, same size): frames shown per ~10 s window 128-174 (median ~138)
  vs ~105-115; presenter GPU wait 13-22 ms vs ~30; GPU busy median 0.66 vs 0.83 (metal14's flush policy: only written
  surfaces invalidated, display surfaces skipped). backboardd's display thread ~51 % of a CPU, GPU 66 %: neither full,
  the frame is serial (CPU then GPU).
- **PanVK's load is dyld's CPU, not the disk**: "metal15: PanVK load N ms: this thread's CPU M ms" with M = N (backboardd
  1829/1825, PosterBoard 5883/5386, AegirPoster 2731/2723, Pride 2.6-3.9 s, Messages 4605/4077, Safari 3254/3250);
  page faults ~130-200, page-ins 0 after the first process (the file 65-75 % in memory). The library has no
  initializers (no __mod_init_func) and 22,823 rebases; its bind opcodes hold **7435 flat-namespace weak_import binds**
  (every one in __DATA_CONST __const, pointer, addend 0): Mesa's entrypoint tables reference _panvk_*, _panvk_vN_*,
  _vk_common_*, _vk_cmd_enqueue_*, _wsi_* weakly and the iOS link leaves the undefined ones to load time
  (-undefined dynamic_lookup). dyld searches every image of the process for each and finds none (no image exports
  them; SweetMTLDriver neither): the more images, the slower (PosterBoard, Settings, Messages). mlock: EPERM.
- **AegirPoster**: both launches lived (device open 117-147 ms with 0181). **Pride**: 8 launches got the GPU (metal.allow
  works), pipelines made (render and compute, Depth16 draws), then **7 x SIGABRT: "MISSING NBCommandBuffer
  -userDictionary"** (Metal SPI). Crashes otherwise: assetsd x6, contextstored x1 (as before).
- **metal16**:
  - `tools/panvk-ios/unflat.py`: removes the flat-namespace weak_import binds of entrypoints (regex of panvk-ios.yml's
    check) from LC_DYLD_INFO_ONLY's bind opcodes, re-encodes the 17 others (identical, checked with llvm-objdump),
    pads with BIND_OPCODE_DONE (no offset moves); the slots already hold 0 in the file. `--resign` rehashes the ad-hoc
    signature's pages in place (the input's hashes are checked first). Applied to the phone's PanVK (drop-metal11's,
    sha256 9f398a24...): bind stream 343,536 -> 269 bytes, 85 page hashes, result sha256 a7669237...; panvk-ios.yml
    runs it before codesign from now on.
  - driver: NBCommandBuffer userDictionary (a mutable dictionary per command buffer), errorOptions, logs (empty),
    presentDrawable: / atTime: / afterMinimumDuration: (presented at completion), computeCommandEncoderWithDescriptor:,
    blitCommandEncoderWithDescriptor:; device dedicatedMemorySize (0: unified); **lenient processes**
    (/var/sweet/lenient, default PridePosterExtension): a selector no bridge object has answers 0/nil and is logged
    "MISSING class -sel (answered 0, lenient)" instead of raising; pin only with /var/sweet/pin.
  - kernel unchanged (payload-metal15); drop-metal16 with metal.allow left as it is (allow empty) and the unflat PanVK
    copied into the drop folder before pack-dropbox.

### 2026-12-05 10:20 — metal16 observed (fetchult66); metal17
- payload-metal15 + drop-metal16 with the unflat PanVK copied in (installed: SweetMTLDriver 21,655,472 bytes,
  libvulkan_panfrost.dylib 18,244,896 bytes, sha256 a7669237...). The user: apps and the phone clearly more responsive,
  Settings > Accessibility no longer crashes (it asked dedicatedMemorySize in earlier boots).
- **PanVK load 1.8-5.9 s -> 7-11 ms in every process** (backboardd 1767 -> 11 ms, PosterBoard 5442 -> 8, AegirPoster
  2724 -> 8, Messages 4605 -> 8, Safari 3254 -> 8-9, Pride ~3000 -> 7-9); CPU = time, 103 faults, 0 page-ins. Pride is
  ready ~300 ms after exec, AegirPoster lived. 0 GPU faults / 0 resets in 374 windows.
- **Pride**: no MISSING (lenient answered nothing): it now makes its pipelines and draws (Depth16 warnings each launch),
  then **16 of 16 launches SIGSEGV at address 0x18**, pc = lr + 4 (a NULL returned by the call just made, read at
  +0x18), on the main thread from a run-loop observer: CoreFoundation <- QuartzCore x2 <- two shared-cache images
  (unslid 0x1e7a0xxxx, 0x205b34xxx) <- 0x1d3fexxxx-0x1d40axxxx (crash at unslid 0x1d40afa80). One launch of the 16
  also had "render pipeline refused (#1): RasterSampleCount ... FramebufferColorSampleCount(2)" (2x MSAA over
  BGRA8Unorm_sRGB; the Mali has 1 and 4). The user sees one Pride wallpaper black with the clock cut in half, the
  other grey.
- Crashes otherwise: assetsd x6, fileproviderd x2, PhotosFileProvider x2, MobileSlideShow x2 (SIGABRT), contextstored,
  BatteriesWidget (as before).
- backboardd per command buffer (telemetry K rows): 14-29 render passes, 63-152 draws, 11-19 Mpx of fragments,
  commit-to-callback 50-82 ms; scheduled waits 0.5 ms on average: the GPU's work per frame is what bounds the frame rate.
- **metal17** (driver only; kernel payload-metal15, PanVK stays the installed unflat one):
  - crash reporter: every driver process logs an uncaught Objective-C exception (name, reason, 24 frames) before its
    old handler; processes in /var/sweet/crashlog (default PridePosterExtension, MobileSlideShow) log SIGSEGV / SIGBUS
    / SIGILL / SIGTRAP / SIGABRT with registers, the code at the crash and before the return address (the call's
    target, or x1 = the selector loaded before an objc_msgSend), and 32 frames named by dladdr, then crash as before.
  - 2x multisampling held as 4x (textures, render pipelines, pass default) when the device has 4x
    (/var/sweet/nomsaa4: off); logged "metal17: 2x multisampling held as 4x (the device answers 2x N, 4x M)".
- fps first (the user, 10:40: the important things first). What fetchult66 already says about a frame while moving:
  - frames: the driver's pace lines give 25-32 fps "moving" in the good windows (e.g. 230 frames in 10 s: 54 <= 17 ms
    apart, 103 <= 34, 43 <= 50), 18-22 in heavy ones; the presenter's 10 s averages (11-22) include still moments.
  - CPU: backboardd's display thread at 50-75 % of a CPU (on CPU 6, a Cortex-A75), ~24-32 ms of CPU a frame; its
    hottest callers are QuartzCore's own (unslid 0x1882d5658, 0x188303454, 0x1882cbb90), this driver ~20-30 %.
  - GPU (0178 windows during the fastest 10 s): 256 chains in ~170 ms, GPU busy ~75-85 %, **both slots at once 0 ms**:
    one slot runs while the other's next chain "waits for it" (~95 % of the time) -- every chain depends on the one
    before (PanVK JM orders each batch after the previous, and the single tiler heap would forbid more anyway); the
    vertex/tiler slot is ~25 % of the GPU time, never overlapped with fragments; "nothing runs (nothing queued)" ~25 %.
  - presenter: GPU wait 10-28 ms, scan wait ~9 ms, copy ~3 ms a frame, on its own thread (CoreAnimation is never told
    a swap completed: SwapWait returns at once, no completion notifications).
- metal17 adds for fps: (1) "metal17 waits": a thread of backboardd samples CoreAnimation's display and render-server
  threads every 2 ms (running / waiting, and the waiting stacks 10 deep, named by dladdr), 6 top stacks a thread every
  10 s (/var/sweet/nowaitprof: off); (2) "metal17 frames": per display frame, creation to commit, time inside commit,
  the committing thread's CPU since its previous frame, commit to done (median/90th), with the pace line every 10 s.

### 2026-12-05 11:00 — metal17 observed (fetchult67); metal18
- payload-metal15 + drop-metal17 (driver 21,722,432 bytes). **No touch replay this boot**: /var/tmp/sweetab.state
  outlived the boot and the abtest text was the same as metal15/16's, so "phase 2 ... since 36444 s ago", "its touch
  replay was due 36399 s ago, not again" (fetchult66 had none either). Data from the user's own swipes.
- **Pride (metal17 crash reporter, 16 launches, the same every time)**: SIGSEGV at 0x18 on the main thread in
  **MPSCore `MPSAutoCache::MPSAutoCache(id<MTLCommandBuffer>, id<MTLTexture>)` +0x9c**, called from MPSImage (+0x2198
  <- +0x1d3d8 <- +0x3bf4) <- PridePoster (+0x5048, +0x5628) <- MetalKit (MTKView draw, +0x22c8/+0xe97c) <- QuartzCore
  (display link). Code before the crash: x0 = a class; bl (libobjc, alloc); x2 = x22; bl MPSCore+0x738a0 (an
  objc_msgSend stub, selector not decoded yet) -> x21 = nil; ... ldr x8, [x21, #0x18]: an `[[X alloc] initWith...:]`
  of Metal Performance Shaders returned nil (MPS refusing our device or something it made with it). The photos: Pride
  black with the clock cut, the other grey; Unity, Emoji, Collections, Color draw (one Emoji preview half black).
- **Frames (metal17 frames, backboardd)**: heavy windows: encode (creation -> commit) 22-35 ms median, in commit 3-5 ms
  (p90 10-33), the committing thread's CPU per frame 25-38 ms, commit -> done 21-44 ms; very heavy: 61-67 / 29-31 /
  69-75 / 67-70 ms; light windows (420-512 frames in 10 s): 4.9 / 2.1 / 8.6 / 5.8 ms -- the path does 50+ fps when
  the frame is light. The CPU per frame ~= the encode time: CoreAnimation's frame work is CPU-bound while it runs.
- **Waits (metal17 waits, display thread)** while moving: running 55-65 %; waiting in its run loop (idle, next vsync)
  9-28 %; **inside PanVK's SUBMIT ioctls (DRM_IOCTL_PANFROST_SUBMIT 0x80306440, panvk +0x61d60 vertex/tiler and
  +0x61de0 fragment) 5-19 %** -- the chains-ahead limit (64) while the GPU is behind; on a QuartzCore mutex
  (QuartzCore+0x270ef8) 2-9 % (43 % in one window) -- the render-server thread holds it while it, too, waits in SUBMIT
  (13 % of its samples) or does Metal work. Render-server: mostly idle in its run loop.
- **GPU (passprofile, chains > 1 ms)**: fragment 828x1792 load (the composite into the swap surface) 1431 x 3.9 ms =
  5.6 s; **the shadow pass 720x1604 (our panel scaling) 597 x 2.3 ms = 1.35 s**; vertex/tiler 828x1792 774 x 1.4 ms;
  backdrop captures 830/831x1794 at full size 3.4-4.4 ms each. Passes by framebuffer: 828x1792 13473, 64x64 7226,
  720x1604 4043. Kernel JS_CONFIG flushes the GPU caches at both ends of every chain (no flush reduction).
- **Surface cleaning at commit**: 9.1 s of CPU in 250 s, 96.8 GB, ~15 surfaces / ~16 MB a command buffer.
- **metal18** (driver only; payload-metal15, the unflat PanVK stays):
  - abtest: a phase begun before this boot started is from another boot -> the phases begin again (kern.boottime).
  - "seedskip" (abtest token, /var/sweet/seedskip): a surface is cleaned at commit only if its IOSurface seed changed
    since its last clean (CPU writes lock/unlock and bump it); "J surface cache seed-left" counts the skips.
  - "metal18 cpu": the display thread's running samples (every 4 ms: suspend, read the stack, resume): innermost image
    (this driver / PanVK / QuartzCore / Metal / other), the driver anywhere on the stack, top 10 offsets in each of
    the three (named later with metal2-symbols and PanVK's symbols). /var/sweet/nocpuprof: off.
  - crash reporter: every bl in the window with its target, and the selector of objc_msgSend stubs.
  - abtest "160 base;160 seedskip;0 base;replay 45 10".
- Ahead, by expected gain (fps work): (1) GPU: vertex/tiler never overlaps fragment ("both slots at once 0 ms",
  slot 1 ~24 % of GPU time): PanVK orders every batch after the previous one and has one tiler heap; two heaps used in
  turn would let the next batch's tiler run during this batch's fragments; (2) native 720x1604 (-22 % pixels, no
  shadow pass, a 1:1 or zero-copy display) once UIKit's status bar is fixed for 360x802 pt (720 rows are 2880 bytes,
  64-aligned: no pitch mismatch as at 750); (3) the display's own overlay showing the GPU's frames (no CPU copy, no
  scan wait); (4) CPU: the driver's share of CoreAnimation's frame (metal18 cpu) and its hottest functions.

### 2026-12-05 12:30 — metal18 observed (fetchult68); metal19 (CPU first; Pride)
- payload-metal15 + drop-metal18. abtest ran all three phases with their replays (base pid 215, seedskip 311 and 347;
  "touch replay of 10 rounds asked: ok" each): the kern.boottime reset works.
- **Frames (metal17 frames, backboardd), the same in every phase**: moving 25-28 fps; encode 31-32 ms median, in commit
  5.0-5.2 ms, the committing thread's CPU 33-36 ms a frame, commit -> done 42-45 ms. The CPU per frame is the frame time:
  CoreAnimation's display thread is the wall, not the GPU (256-chain windows 60-80 % busy while moving, 823 MHz).
- **seedskip**: 446 surfaces left (0.5 GB) of ~30,000 cleaned (29 GB) in a phase: nothing measurable. A command buffer
  cleans ~25 surfaces, ~24 MB, **~2.4 ms of the display thread** (2.89 s over 1202 commits): half of "in commit".
- **CPU (metal18 cpu, ~21,000 running samples)**: innermost in this driver 62-63 %, PanVK 18 %, QuartzCore 17-18 %;
  the driver anywhere on the stack 81-82 %. Flat: the ten commonest exact addresses held 9 % of the samples. Named:
  sys_dcache_flush + flushSurfaces ~3.8 % of all, RawVec::finish_grow at its malloc/realloc calls ~3 %; in PanVK the
  return from the shim's IOConnectCallStructMethod (time in the kernel: SUBMIT and the rest) ~3.8 % of all, the pass
  log's fprintf (sweet_drm_note_pass) ~0.8 %, a malloc site ~0.8 %. Symbolizing metal18 lines: /tmp/m18syms.txt
  (same build, offsets from the header, no shift).
- **Pride**: the bl decoded: `objc_msgSend [x0 initWithCommandBuffer:]` answered nil (16 of 16 launches), MPSAutoCache
  then loads [nil + 0x18]. No lenient selector was asked this boot: every selector MPS sent to our objects exists. The
  device answered `supportsFeatureSet:` NO for every set, which is how MPS decides whether it supports a device.
- **Photos** (MobileSlideShow): NSInternalInconsistencyException "Invalid parameter not satisfying:
  assetsDataSourceManager.dataSource.numberOfSections == 1" in PhotosUICore: the library's data, not the GPU.
- **Presenter** (SWEET FB, moving windows): ~110 frames shown / 10 s, copy ~3.2 ms, scan wait 8-9.5 ms, GPU wait ~30 ms.
- **Other MT6768 port** (github.com/efremmanac-prog/xnu-kernel-mtk-helio-coful, Moto G31, HakiOS's xnu-kernel-mtk-helio,
  2 commits of 2026-12-04, 4 files): fb_flip=1 points OVL0 layer 0 (DISP_OVL0 + 0xf40, L0_ADDR) at a second picture
  inside LK's framebuffer -- the frame is still copied by the CPU into it (no tearing, same copy); "mali_mhz=950" (our
  chip's gpufreqv2 working table stops at 823 MHz, segment 3); CPUs 2.0/1.7 GHz (ours too: go-ios.sh). No fps figures.
  For our zero-copy display later: OVL0 L0_ADDR at 0xf40 on another MT6768 board.
- **metal19** (driver + PanVK; payload-metal15 stays; no kernel change):
  - Pride: in /var/sweet/featuresets processes (one name a line or "all"; default PridePosterExtension)
    supportsFeatureSet: answers the iOS GPU-family sets by their family through supportsFamily: (GPUFamily1..5 =
    Apple1..5; the device claims Apple1-3). There, 0.3 s after the device opens: "metal19 mps: supportsFeatureSet
    iOS_GPUFamily2_v1 ..., MPSSupportsMTLDevice ..." and "+[MPSCommandBuffer commandBufferWithCommandBuffer:] answered ...".
  - CPU, the Rust library: ThinLTO (`lto = "thin"`) and LSE atomics (`+lse`, A75 and A55 have them) in metal2.yml.
  - CPU, the commit's surface cleaning shared among the cores (dispatch_apply, pieces of 1 MB; DC CIVAC by address
    reaches every core's cache). "J surface cache commits n= us= max= shared-among-cores=" is the committing thread's
    wait; in shared commits "J surface cache n=" counts commits, not surfaces. Token "flushserial" = the old way.
  - CPU, PanVK: the pass log and batch sites off (token "passlog" or /var/sweet/passlog for a pass study).
  - Profiler v2: by function (LC_FUNCTION_STARTS of each image, the dyld cache's too), self and inclusive, every 8 ms
    of running, frames read in place from the stopped thread's stack; "metal19 cpu fn ab=..: <image> inclusive|self N
    (offset:samples)" -- offsets are function starts: exact symbol addresses in metal2-symbols / PanVK's symbols. Waits
    every 4 ms. Token "noprof": no sampler at all (what it costs).
  - Seeds looked at on every commit (skipped only with seedskip): "J surface cache seed-unchanged / seed-first /
    seed-changed": whether the misses are new keys (the address in the key changing) or CPU writes.
  - abtest "160 base;160 noprof;160 flushserial;0 base;replay 45 10".
  - **Deferred: vertex/tiler beside fragment.** Not on the critical path while the display thread's CPU is (35 ms a
    frame against a GPU 60-80 % busy). Design kept: the kernel's submit() makes every chain wait for the client's newest
    chain on both slots (fLast[0], fLast[1]) and PanVK's queue->sync is an in_sync of every vertex chain; one tiler
    heap (CREATE_BO 128 MB flags 3). A shim-level heap switch per batch is possible with v7's layouts
    (refs/Dracen-W_Mali-G52/third_party/mesa-panfrost/v7.xml: Tiler Job +72 tiler context pointer, Indexed Vertex Job
    +72 too, Tiler Context +24 heap pointer, Tiler Heap base/bottom/top at +8/+16/+24, job header type in word 4 bits
    1-7, next at +24) plus requirement bits telling the kernel which heap a batch used, so a vertex chain waits for the
    last fragment chain on its heap instead of the newest one. Compute chains (type 4) keep the full order.

### 2026-12-05 12:40 — metal19 observed (fetchult69)
- payload-metal15 + drop-metal19; phases base (pid 214), noprof (298), flushserial (343) ran with their replays (the fetch
  came before phase 4). No backboardd crash.
- **Moving windows (metal17 frames)**: base 24.6-27.7 fps, encode 31-33 ms, in commit 3.6-3.9 ms, CPU 35-36.4 ms a frame;
  noprof 26.1-28.5 fps, 30.5-32.9 / 3.5-3.7 / 34.1-35.7 ms; flushserial 25.1-27.0 fps, 30.2-32.8 / **4.7-4.9** / 35.3-37.0 ms.
  So: the shared cleaning takes ~1.1 ms a frame off the display thread (commit 4.8 -> 3.7 ms); the sampler costs
  nothing measurable; ThinLTO + LSE: encode and CPU a frame as metal18's (31-33 / 33-36 ms) -- no measurable gain.
  fps unchanged within the noise (~26-27 moving).
- **Seeds**: in a 150 s phase 485 surfaces unchanged, **85 first seen**, the rest (~29,000) seed changed: the keys are
  stable, something unlocks nearly every surface for writing every frame. seedskip cannot help until that is found.
  (The fetch cuts telemetry lines at ~100 characters: "seed-changed" is cut; keep new rows short.)
- **Pride**: "metal19 mps: supportsFeatureSet iOS_GPUFamily2_v1 YES, MPSSupportsMTLDevice YES" and
  "+[MPSCommandBuffer commandBufferWithCommandBuffer:] answered an object" -- MPS takes the device now -- and still the
  same crash (MPSAutoCache +0x9c, 26 launches): the object made with initWithCommandBuffer: there is of another class, or
  refuses Pride's command buffer. Next: name the class (enumerate the classes with -initWithCommandBuffer:, log a nil).
- **CPU by function (metal19 cpu fn, base, 3787 samples)**: driver inclusive 0xa8c320 36 %, 0xa79328 35 % (self 3.6 %),
  0xe5a4/0xe3e8 32 % (frontend: low offsets), 0xd12698/0xa8b0d4/0xa78578 31 %, 0xd018/0xd0c948/0xa788c0 18 %,
  0xa8e410 17 %, 0x107b8/0x13c44 10.5 % (13.8 % with flushserial: the commit path); self: 0xa79328 3.6 %, 0xd7e2a4
  3.1 %, 0xa8e410 1.7 %, 0x10dbc 1.6 %. PanVK: 0x408168 4.0 % self (the shim's kernel call) under a ~4 % chain
  (queue submit); QuartzCore 75 % inclusive at its top, ~12 % self in its top 40. Names need metal2-symbols and
  panvk-ios-symbols of these runs. **80 % of the samples have stacks deeper than 40 frames**: outer callers are not
  counted -- go to 128 frames.

### 2026-12-05 16:30 — air1: HakiOS-MTK's Metal driver beside metal2 (user chose "B"); metal20 small items
- **Why**: metal16-19 profiles put the ceiling of metal2 (NativeMetal -> metal2vulkan -> PanVK) at the display thread's
  CPU, ~0.2 ms a draw and ~0.8 ms a pass, flat across the stack (fps ~26-27 moving). The user chose option B: a lean
  Metal driver straight on Gallium panfrost, as HakiOS-MTK has (github.com/oosexgang/xnu-kernel-mtk-helio, MIT, pinned at
  fa0e15fe6a991a0ec28157a934103c65b8f86038; the base of the coful MT6768 port), with metal2 kept as the fallback.
- **tools/air** (README.md there): `patch-air.py mesa` (after patch-mesa.py, Mesa 25.0.7): their AIR frontend as
  src/compiler/air + air-frontend.patch, their panfrost-hakios-perf.patch without the pan_job.c hunk (every UBO pushed,
  16-bit UBO loads widened, small private arrays in registers, no transaction elimination), air_metal.c into libOSMesa
  with `sweet_panfrost_screen()` for the screen and `sweet_air_surface_fd()` (IOSurfaceLookup -> 16 KB-aligned pages ->
  DC CIVAC -> `sweet_drm_import_host`) for rwa_texture_from_surface; their `hakios_drm_*_seq` left absent (-Wl,-U):
  synchronous command buffers. `patch-air.py plugin`: their hakiosmetal.m + src/metal/*.cpp; paths to
  /usr/local/lib/libsweet-air.dylib and /usr/local/share/sweet/air/; drawable.cpp describes a surface with IOSurface's
  calls instead of their HakiosGPU service (`air_inplace=0` = their copy roads); surfaces.cpp/cmdbuf.cpp clean and
  invalidate every surface read or drawn in place at -commit (`air_noclean=1` off); log.cpp replaced by
  sweet_air_log.c; inject.c's function-constant hooks (camtl=1) copied verbatim into sweet_air_specialize.c.
  `sweet_air_glue.h` (forced include) turns their `sysctlbyname("kern.hakios.*")` into lines of /var/tmp/sweetair.log and
  adds /var/sweet/air.args to "kern.bootargs" (their switches: rwm_finish=1, rwm_async=1 ...).
- **air-ios.yml** (macos-15; on push of tools/air/**, tools/metal2/mtltest.*): libsweet-air.dylib (libOSMesa + air,
  install name changed, checked for rwa_device_open/render_create/render_draw/compute_create/texture_from_surface/...),
  libsweet-air-metal.dylib (their driver; Metal's private _MTL* classes found missing at the first link are -U'd and
  linked again), mtltest under three names, air.allow = mtltest-air, mtltest-airqc; artifacts air-ios, air-ios-symbols,
  air-ios-logs.
- **SweetMTLDriver** (metal2.yml): a process in /var/sweet/air.allow, or backboardd in an abtest phase with the token
  `air` (SWEET_AIR), gets `[[HakiosMetalDevice alloc] initWithAcceleratorPort:]` from libsweet-air-metal.dylib after
  `sweet_air_specialize()` (/var/sweet/air-nospecialize: not); metal2 if it cannot be made. Log: "air1: device ...".
  ab_apply (with metal7/8's defaults before it) now runs before the choice of driver. In an air phase backboardd keeps
  the wait/CPU profiler with the images libsweet-air-metal / libsweet-air.dylib in the DRIVER/PanVK slots.
- **mtltest**: lines prefixed "[name pid]"; new `bench draws` (1 pass x 300 draws, 32 bytes setVertexBytes +
  setFragmentBytes each, blending) and `bench passes` (30 passes x 8 draws, load/store), medians of rounds 2-6, "us a
  draw" / "us a pass" also in RESULT -- the same numbers for metal2 (mtltest) and air (mtltest-air). `mtltest-airqc`:
  QuartzCore's own default.metallib through the device: functions by type, kernels -> compute pipelines, fragments ->
  render pipelines with up to 3 vertex functions (longest shared name prefix first), refusals logged, ~200 s budget,
  "qc RESULT: kernels a of b, fragments c of d".
- **metal20 small items**: notePassShape only with passlog (1.6 % self in metal19); CPU profile 128 frames deep.
- **drop-metal.yml**: input `air_run` (air-ios run): the artifact's tree into the drop, `run mtltest-air` and
  `run mtltest-airqc` appended to root.cmd (every boot); fails if the driver bundle lacks the air1 routing.
- Round plan: payload-metal15 (no kernel change); drop from metal2 + air-ios runs; abtest
  "150 base;120 air;0 base;replay 45 10": phase 2 puts backboardd on air for 2 minutes (if CoreAnimation fails there it
  restarts until the phase's time is up; phase 3 is metal2 again). Read: sweetmtltest.log (RESULT lines of mtltest and
  mtltest-air, bench lines, qc RESULT), sweetair.log, sweetmtl2.log "air1: device", the presenter's frames shown per
  10 s and the metal18/19 cpu rows per phase.

### 2026-12-05 17:30 — air1 observed (air_fetch1): CoreAnimation runs on air, ~45 % more frames, a fifth of the CPU; air2
- Boot: payload-metal15 + drop-air1 (abtest "150 base;120 air;0 base;replay 45 10"); phases ran: base pid 214, air pids
  301 (23 s) and 322 (97 s, the replay), base 351.
- **mtltest-air / mtltest-airqc**: "device nil" in 1669 / 24 ms -- root.cmd's `run` comes before sweetaccel-d starts
  (pids 220/222, sweetaccel-d 223). No bench, no QuartzCore check. (The phone's sweet-boot.list is now only sweetroot,
  install-wrap, sweetsvc: no metal2 mtltest this boot either.)
- **backboardd on air** (sweetair.log, sweetmtl2.log, kernel log):
  - device made in 123-215 ms ("the compiler library Mali-G52 r1 (Panfrost)"); QuartzCore's pipeline library read
    ("451 modules, 986 pipelines" -- specialized AIR modules, no constants needed); the frame surface drawn in place
    (surface 81/96, 828x1792, 3328 bytes a row); one 'LA08' (format 30) surface copied in instead.
  - pid 301 died after 23 s: **"Metal failed to build render pipeline"** (CRASH sig 6) -- their library refused
    fixed_frag_lph_cph (label ..._TimgA2Xhf_IsrcN3Oc3mtc4) for storing [[depth]] without a depth attachment. pid 322 ran
    to the phase's end without meeting it.
  - **Frames shown (presenter, 10 s windows)**: air 151-165 (one 100, one 116 at the edges) against metal2's
    103-113 in phases 1 and 3, the same scripted touches: **~1.45x**. metal2's CA frames in those windows 124-140
    ("moving 27-29 fps"); air ~16-19 command buffers/s over 5 s windows.
  - **CPU**: backboardd 44-49 % of a CPU on air vs 61-67 % on metal2; the display thread **433-489 samples of 2 ms per
    10 s (~9 %) vs 1760 (~35 %)** -- ~5 ms a frame against ~27 ms. The sampler thread (sweet-waitprof) is ~7.5 % in both.
  - Their perf lines in steady replay: 81-106 cb / 5 s, ~6000-6900 draws / 5 s (~70 a cb), "cpu" (work run at
    commit) 9.6-10.8 ms/cb, **gpu wait 9.4-12.2 ms/cb** (every commit finished the GPU: no job numbers without their
    kernel), between commits 34-46 ms; per draw: state ~30 us, draw_vbo ~90-100 us.
  - GPU: 0 faults, 0 resets; busy ~10-20 % of the time (256 chains per 0.25-1.7 s, ~0.5-1 ms each).
  - Presenter on air: "GPU wait 0, scaled here" -- the CPU scaled every frame (copy ~15.3 ms) since metal10's shadows
    are metal2's; scan wait ~7.5 ms.
  - Pipelines built when first used: 370-600 ms each ("slow pipeline"), ~30 in the first 10 s of each window server.
- **air2** (tools/air/README.md "air2"): depth stores dropped instead of refused; commits not waited for (Gallium
  fences as job numbers; token `airsync` / `air_sync=1` = air1's way); GPU-scaled shadows and snapshots for air in
  SweetMTLDriver (`airhook`, swizzled HakiosMetalCommandBuffer; metal2.yml links -lz); `air2: pace` line;
  rwm-recipes.txt (83 recipes rebuilt from air1's rwr lines) + warm-up reading QuartzCore's own default.metallib;
  mtltest-air(qc) wait for sweetaccel-d in a background copy.
- Round plan: payload-metal15; drop from metal2 + air-ios; abtest "90 base;150 air;150 air+airsync;0 base;replay 45 10"
  (air with async commits, then air as in air1, then metal2). Read: `air2: pace` vs metal2's pace, presenter frames
  and GPU wait per phase, sweetshot-air-*.txt, crashes, mtltest bench (metal2 vs air) and qc RESULT.

### 2026-12-05 20:55 — air2 observed (air_fetch2): air ~1.55x metal2's moving fps; air3 (kept big-stack threads, metal2's cleaning rules)
- Boot: payload-metal15 + drop-air2 (abtest "90 base;150 air;150 air+airsync;0 base;replay 45 10"); phases ran: base
  pid 213, air 294, air+airsync 333, base 440. No backboardd crash (kernel CRASH lines: PridePosterExtension 26,
  assetsd 11, contextstored 1).
- **air (pid 294)**: `air2: pace` moving **42.8-46.0 fps** (200-223 frames / 10 s) against metal2's 26-29 (single
  windows 31.8, 33.9); presenter 199-270 frames / 10 s, all GPU-scaled, GPU wait 0.7-7 ms, against metal2's 107-125 and
  ~30 ms. Shadows on ("shader 7220 bytes, library made"; surfaces 126/127 -> 128-131). fixed_frag_lph_cph: "2 stores to
  [[depth]] dropped" once per window server: no refusal, no abort. Warm-up: 83 of 83 built in ~6.7 s, 75-79 used.
- Their perf lines (steady): 114-126 cb / 5 s, ~75-80 draws a cb; run at commit 11.8-12.2 ms/cb (wall); gpu wait
  0.4-0.6 ms/cb (the fences work); made -> committed 2.3-2.5 ms, made -> run 4.0-4.4 ms: ~1.7 ms between -commit and the
  run (cleaning + a new thread). Per draw: check 5, bindcheck 4, state ~42, resources ~6, draw_vbo 103-112 us.
  Completed handlers wait on their own queue (~11 ms each, off the display thread).
- **CPU (PRF)**: backboardd 57-66 % of a CPU on air (kernel 41 % of it) against 63-73 % on metal2 (kernel 30 %). On air
  only ~29 % of its samples were on CPU 6 (the display thread: 706-716 samples / 10 s), ~70 % on CPUs 0-5: each
  commit's work runs on a thread made for it (their rwm_on_big_stack: pthread_create with 16 MB, then join; ~25 a
  second) wherever the scheduler puts it, mostly an A55, cold. metal2: ~62 % on CPU 6. sweet-waitprof ~8.7 % of a CPU.
- **Cleaning in air2**: every commit cleaned the frame surface twice (drawn, then sampled by the shadow pass) and the
  shadow (720x1604): ~16 MB a frame that the CPU never writes, plus the sampled layers, on the display thread.
- **airsync phase (pid 333)** lost: 4-11 frames / 10 s, the GPU reset 39 times ("chain on slot 0 did not end in 2000 ms
  (status 0x8)", chains waiting 1-2 s to start) for exactly the time mtltest-air had the GPU (it started 240 s + 40 s
  after boot: running("sweetaccel-d") never found it). mtltest-air: render pipeline 2098 ms, 187 ms a render, 21.3 ms a
  draw, then SIGSEGV in the passes bench; one "THE GPU DID NOT FINISH the command buffer" in 333. Open: two air clients
  at once, or mtltest-air's own work.
- mtltest (metal2): 82.8 us a draw, 1067 us a pass, all checks passed. mtltest-airqc: kernels 3 of 7 (tile_downsample_*
  refused: air.imageblock), fragments 71 of 95 (the 24 refusals are the test's pairing with vertex functions that read
  attribute 0 without a vertex descriptor).
- Snapshots (11): the UI right on air (App Library, home, dock, lock screen, transitions); 333-0 black (the hung
  phase). User's photos (air phase): lock screen right; Today View widgets show a dotted pattern on the blur -- camera
  moire or a blur artefact, asked.
- 'LA08' 162x126 (format 30, RG8) takes their copy road: the library maps RG8 but drawable.cpp's in-place table lacks it.
- **air3** (tools/air/README.md "air3"): kept big-stack threads (sweet_air_worker.cpp; the display thread's,
  sweet-air-display, bound to CPU 6 by 0170's name; autorelease pool a call; tokens aircall / airnobind); commit-time
  cleaning by metal2's rules (the display's own surfaces left to the kernel with fbcaps bit 0, each cleaned once when
  first seen; every sampled surface; dispatch_apply from 2 MB; token aircleanall); an "air3 10s" line; the profiler
  watches and CPU-samples sweet-air-display; drop-metal runs mtltest only with air_tests.
- Round plan: payload-metal15; drop from metal2 + air-ios (air_tests empty, checks "sweet-air-display"); abtest
  "90 base;150 air;150 air+aircall;0 air;replay 45 10". Read: pace and presenter per phase; "air3 10s" (cleaned and left
  MB, ms, handover); two SWEET BIG lines per air window server; PRF per-CPU split and sweet-air-display's samples; their
  perf "cpu ms/cb" and per-draw times, air against aircall; snapshots.

### 2026-12-05 22:30 — air3 observed (air_fetch3): GPU at 299 MHz, kernel cache flushes, a hanging pipeline; air4
- Boot: payload-metal15 + drop-air3 (abtest "90 base;150 air;150 air+aircall;0 air;replay 45 10"); phases ran: base
  pid 218, air 285, air+aircall 325, air 445 (fetch during the last). No backboardd crash.
- **GPU at 299 MHz**: "GPU clock 299 MHz from Android's mfgpll (outside 400-850): syspll_d3, now 299 MHz" (every boot
  before: 795-823, Android's mfgpll kept). The frame's fragment chain took ~25 ms (air2: 9-10): every phase GPU-bound
  (256-chain windows ~99 % busy, presenter GPU wait 22-90 ms). metal2 moving 8-18 fps, air 21-30: no comparison with
  air2's 43-46. Before the next boot: OPP 0 fixed and checked (gpufreq_status), phone not hot.
- **air3 as built**: "SWEET BIG" twice for 285 and 445 (display thread + kept thread); backboardd's samples 55-62 % on
  CPU 6 (air2: ~29 %), sweet-air-display its busiest thread; handing over 0.10-0.11 ms; aircall (325) one SWEET BIG.
  Cleaning at commit 0.04-0.06 ms (9-34 surfaces, 17-46 MB per 10 s), the display's own left to the kernel 0.8-1.4 GB
  per 10 s.
- **Kernel 64 % of backboardd (285)**: air asked for **mode 1** ("a client asks for mode 1: queued"; metal2 asks 3), so
  SweetMaliUserClient::submit cleaned all imported pages before every SUBMIT and ::waitBO invalidated them after every
  WAIT_BO that found its buffer idle (invalidateImported): KT FlushPoC_Dcache ~3500 + clean_mmu_dcache ~1100 samples,
  KC waitBO 3430, dcache_incoherent_io_flush64 3528, submit 1103 (symbols: k17 kernel 09854e9e). User side (air3
  symbols): rwm_run_works 1755 inclusive, of it drmIoctl/call 1213 (kernel), panfrost_bo_create 897 ->
  panfrost_bo_cache_fetch 811 -> panfrost_kmod_bo_wait 808 (Mesa's buffer cache asking WAIT_BO of every cached buffer;
  the shim's fix44 answered 0 of ~2500), submit 324, panfrost_emit_const_buf 299 self. Their "cpu" per buffer 19-26 ms.
- **Hanging pipeline**: com.apple.coreanimation.draw.PBGRABsovXm_TmuaA2Xhf_Ixrg_Isqr (fixed_vert_lph_spc /
  fixed_frag_lph_cph; constants as ...TmuaA2Xhfn_Isrc_Isqr, which draws), built on demand ~1 s after the touch replay
  starts ("slow pipeline ... 568 ms" in 325, "399 ms" in 445); from then "chain on slot 0 did not end in 2000 ms (status
  0x8)" and a reset every ~2 s: 42 resets in 325, 20 in 445 (0 in 285, which never built it); 3-7 frames / 10 s;
  backboardd's SYNCOBJ_WAITs 2 s each. The same label was built in air2's 333 (airsync), whose hang was put on
  mtltest-air. User: images overlapping during the replay = frames half drawn between resets.
- Snapshots: only 285's (6, right) reached the fetch: sweet-boot's outbox (32 MB, /var/tmp in name order) was full
  before sweetshot-air-325-*. User's photos (air3 boot): Control Center glyphs missing (Focus, torch, two tiles; Wi-Fi
  and Bluetooth show only the slash), battery without its outline (also in air snapshots): the dimmed/vibrant parts.
- **air4** (tools/air/README.md "air4"): mode 3 on air (SWEET_MALI_SELF_COHERENT=1 before the device; the driver
  invalidates its non-display targets when the GPU is done and a surface before -getBytes:; token airkclean / file
  /var/sweet/mali-kernel-clean: mode 1); pipeline guard (quarantine file shipped with the label above: draws kept with an
  empty scissor; new pipelines waited for after the run, up to 1.5 s, quarantined when late; known/quarantined lists in
  /var/tmp; NIR of a quarantined pipeline to /var/tmp/sweetair-nir-*; buffers over 1.5 s named; token airnoguard);
  "air4 10s" line; snapshots as /var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt, earlier boots' removed.
- Round plan: payload-metal15, GPU OPP 0 checked before go-ios.sh; drop from metal2 + air-ios (air_tests empty, checks
  "airkclean"); abtest "90 base;150 air;150 air+airkclean;0 air;replay 45 10". Read: GPU clock line; pace and presenter
  per phase; PRF kernel share and KT/KC of backboardd (air vs airkclean); "air4 10s" (quarantined draws, probes, slow
  buffers); resets; sweetair-nir-* (why the shader hangs); snapshots (Control Center held open 25 s in the last phase).

### 2026-12-05 23:20 — air4 observed (air_fetch4): air at 52-60 fps; the "Isqr" pipelines hang the GPU by content; air5
- Boot: payload-metal15, GPU clock 822 MHz again; abtest "90 base;150 air;150 air+airkclean;0 air;replay 45 10";
  phases: base 217, air 276, air+airkclean 316, air 441. Mode 3 granted to air (30 "mode 3" lines, 1 "mode 1": 316).
- **air (276): moving 52-54 fps** (250-265 frames / 10 s) against metal2's 27-29 (217); 0 resets; user: "perfect, fluid,
  60 fps I think". Their perf: 7.0-8.2 ms/cb (air2 12.2), ~75 draws a cb; backboardd 36-60 % of a CPU, kernel ~35-40 %
  of it (air3 boot: 64 %). Guard: 30 buffers with new pipelines waited for (8-131 ms per 10 s), none quarantined;
  after the GPU 2-10 surfaces invalidated per 10 s.
- **316 and 441 hung**: 42 resets in 316 (mode 1), 1472 in 441 (mode 3), between which 441 ran 56-60 fps (single windows
  65). 24 buffers "took ~2000-4100 ms from -commit to done"; the labels in every one of them include the "Isqr" family
  (PBGRABsovXm_TmuaA2Xhf_Isrc_Isqr, ..._TmuaA2Xhfn_Isrc_Isqr, ..._TmuaA2S1Xhf_Isrc_Isqr, PBGRABsapXm_TmuaA2S1Xhf_Ixrg_Isqr)
  -- the same fixed_frag_lph_cph as the quarantined ..._Ixrg_Isqr -- which were "known" (finished when first drawn):
  the hang depends on what they draw. Independent of mode 1/3. User's photos: frames half drawn (lock screen above, a
  band of the home screen below, black between) -- tiles left from older frames by the resets.
- NIR dumps of the quarantined pipeline: cut by sweet-boot's 1 MB tail (NIR's indentation: up to 447 spaces a line);
  the visible tail of the fragment stage has no loop, deep if/else nesting (bcsel, phi), 18 UBO loads.
- **air5**: the quarantine file takes "*TEXT" lines (every label containing TEXT, met before or after) and ships
  "*_Isqr"; the dump is written "<indent>|text" (one per window server). Next: the full fragment NIR, what the Isqr
  draws were (snapshots), whether anything is missing on screen without them.
- Round plan: same payload, GPU OPP check; drop from metal2 (unchanged) + air-ios; abtest "60 base;150 air;0 air;replay 45
  10"; Control Center held open 25 s in the last phase.

### 2026-12-06 09:55 — air5 observed (air_fetch5): only the first air window server of a boot is clean; air6 (test round)
- Boot: payload-metal15, GPU 823 MHz; abtest "60 base;150 air;0 air;replay 45 10"; phases: base 212, air 283, air 324.
- **283**: moving 52-56 fps (13 windows), 0 resets; Isqr draws unrasterized (6 labels), nothing missing in its 6
  snapshots (home, lock, App Library).
- **324** hung from ~1 s after the replay started (swipe up from the bottom edge, "exec Spotlight"): 46 resets, its 12
  slow buffers ("took 2012-4075 ms") draw only pipelines 283 drew (common: PBGRAXm_A2Xhf, ..._TimgA2Xhf(n)_Isrc,
  ..._TatcA2S1Xhf, ..._TcimA2Xhf_IsrcM1, PBGRAXm_TimgBdsoA2Xhfn_Isrc, PBGRABsapXm_TimgA2S1Xhf_Ixrg); snapshots: App
  Library behind blur, frames mixed with the lock screen. The Isqr quarantine was not the fix.
- Across air2-air5 (4 boots): the first air backboardd is clean (294, 285, 276, 283), every later one hangs (333; 325,
  445; 316, 441; 324), whatever the mode (1/3), the thread model or the guard. GPU addresses are never handed out twice
  (sweet_mali_address), buffer reuse is per client (0173): not those.
- **air6** (test): abtest "60 base;150 air;90 base;0 air;replay 45 10" (air after metal2 instead of after air); hang
  trace: panfrost tags each batch in the shim's chain log, a buffer over 1.5 s writes its passes + the log's last 256 KB
  to /var/tmp/sweetair-hang-<boot>-<pid>-<n>.txt (earlier boots' removed). metal2 unchanged (air4's build).

### 2026-12-06 10:50 — air6 observed (air_fetch6): the hang is not a carry-over; air7
- Boot: payload-metal15 + drop-air6, GPU 823 MHz; abtest "60 base;150 air;90 base;0 air;replay 45 10"; phases: base
  210, air 283, base 323, air 362. Kernel: 71 "did not end in 2000 ms (status 0x8)", all on slot 0.
- **283** (the boot's FIRST air window server) hung from +13.7 s (the base phase's replay still running: it started at
  base+45 s and ran 79 s), then one hang every ~2 s to the end of the phase (63): 6 commits / 10 s, 5 of them over 1.5 s.
  Snapshots: lock screen drawn wrong (black, a strip of wallpaper at the bottom), App Library greyed.
- **362** (air after metal2): clean through its replay and five idle minutes (one frame a minute), then hung at +440 s,
  just after AegirPoster and PridePosterExtension (PanVK) opened the GPU, and at every later minute (the status bar
  clock redraw: +500, +560, +620, +680, +740 s), 8 in all. In air5 too the second air phase hung right after
  AegirPoster/PridePosterExtension opened; in air6's 283 only PosterBoard had opened.
- So "only the first air window server of a boot is clean" (air2-air5) was chance: the first one hangs too.
- Chain tags (air6): the 10 hung chains found in the log are all **fragment** chains of 828x1792 "load" passes (f54,
  d12-d33, no clear). The fragment job's address minus the first vertex/tiler job's (how much batch pool the batch
  used): under 64 KB in 8970 batches, 0 hung; 64 KB or more in ~95 batches, 10 hung. The big pools: air_metal.c uploads
  a constant buffer the shader reads at a run-time offset (note_constant_reads: unknown) whole, the rest of the Metal
  buffer (175-650 KB a draw, out of write-combined memory) into panfrost's batch pool. The GPU reaches 64 KB of a
  uniform buffer at most (panfrost_emit_ubo: 4096 entries of 16 bytes).
- Ruled out this round: the tiler heap (Gallium's: the GPU wrote 36 KB of the 32 MB backed); MMU updates after new
  buffers (sweet_mali_mapped holds the queue idle); start/end cache flushes (JS_CONFIG flushes both ends).
- **air7**: (1) a constant buffer read at a run-time offset is bound in place at a 16-byte aligned offset (the Metal
  buffer itself, no copy) or uploaded 64 KB (SWEET_AIR_UBO_UPLOAD=1: as before); "air7 10s" lines count them. CPU win
  too (each such draw copied 175+ KB out of uncached memory). (2) chain tags add " p<pool>/<varying pool>" buffers.
  (3) kernel 0182: at a hang, MMU irq, AS0 fault status/address, GPU fault, and each slot's chain, JS_HEAD/JS_TAIL and
  status (a page fault stalls AS0 and also shows as status 0x8). payload-metal16 = metal15 + 0182 (scripts/mk16.sh
  once the xnu artifact is in). abtest unchanged from air6.

### 2026-12-06 12:10 — air7 observed (air_fetch7): GPU page faults on instruction fetches; air8
- Boot: payload-metal16 (kernel 0182) + drop-air7, GPU 823 MHz; abtest "60 base;150 air;90 base;0 air;replay 45 10";
  phases: base 215, air 286, base 325, air 362.
- **286** (first air): 0 resets for the whole phase, replay included (air6's first air hung from +14 s). Moving 51-54
  fps. air7 counters: ~4500 constant buffers a 10 s bound in place (each used to be a copy of up to 255 KB out of
  write-combined memory), 20-35 uploaded 64 KB (unaligned).
- **362**: clean through its replay and seven idle minutes; first hang at +440.2 s (AegirPoster opened at +425.6 s,
  PridePosterExtension five times from +429 s), then +487.7, +547.7, +607.6, +667.6 (once a minute) and 9 more at
  +690..+731 s: 15. Batches: 828x1792 load passes, d12-d44, pool "p1/1" (the big pools are gone, the hangs are not).
- **0182 at every hang**: MMU irq 0x1 (AS0 page fault), AS0 fault status 0x1c3 / 0x20001c3 = translation fault level
  3, access 1 = instruction fetch, at 0x215a70000, 0x215ac0000, 0x215b30000, 0x215b90000, 0x215c10000 (3 times),
  0x218430000, 0x215b00000, 0x2189e0000 (4 times): all the first byte of a 64 KB slot, all much older than the hung
  batches (0x2a8c..., 0x315...); GPU fault 0; slot 0 runs the air fragment chain, on its first job; slot 1 idle.
- Reading: the GPU fetched code from the start of a buffer that is no longer mapped (GPU addresses are never handed
  out twice). Code at offset 0 of a buffer: a draw's blend shader (panfrost puts each in a 4 KB executable buffer).
  Bifrost's BLEND for colour target n reads the n-th blend descriptor after the renderer state; panfrost writes
  nr_cbufs of them (pan_cmdstream.c); CoreAnimation's pipelines declare two attachments ("A2", some write only
  attachment 1). A shader writing a target the framebuffer lacks reads stale pool memory: an older draw's blend
  descriptor pointing at a blend-shader buffer closed since (panfrost's cache closes buffers unused for 2 s: after
  an idle minute, after the 2 s hang frames). Fits: the old addresses, offset 0, the same address on consecutive
  frames, the first faults after idle time.
- **air8**: (1) eight blend descriptors per draw on Bifrost, the ones past the framebuffer "off"; (2) panfrost keeps
  executable buffers for the process's life (SWEET_AIR_EXEC_EVICT=1: closed as before); (3) "air8 10s" lines: draws
  whose fragment shader writes past the framebuffer; (4) sweet-drm keeps the last 2048 CREATE_BO/GEM_CLOSE with GPU
  addresses (kernel clock) plus the live buffers, copied into the hang file. Kernel unchanged (payload-metal16).

### 2026-12-06 12:20 — air8 observed (air_fetch7_1): no GPU hang in a whole boot; air9 makes air backboardd's driver
- Boot: payload-metal16 + drop-air8 (with the panvk-ios run that rebuilt sweet-drm with the buffer history); abtest
  "60 base;150 air;90 base;0 air;replay 45 10"; phases: base 55, air 282, base 322, air 351 (635 s, 10+ minutes idle).
- **0 resets, 0 faults** in all 665 of the kernel's 256-chain lines. The last phase: AegirPoster/PosterBoard/
  PridePosterExtension opened the GPU at +428..+441 s (air7 hung there) and nothing happened.
- Moving 53-56 fps on air (phase starts ~30 fps while pipelines compile; one 10 s window at 10 fps when the posters
  started). "air8 10s": ~10% of draws write a colour target past the framebuffer's (2192 of 22280 in one window) --
  before air8 their blend descriptor was stale pool memory: the instruction-fetch faults. Snapshots all right (home, lock
  screen, App Library). The three hang files in the fetch were air7's (boot 1620A541): removed only at a new hang.
- **air9**: air.allow ships with backboardd.orig (backboardd on air at every boot; metal2 if the library cannot be
  loaded); earlier boots' hang files go at a process's first 10 s line. abtest "0 air;replay 45 10" (one phase).

### 2026-12-06 12:40 — air9 observed (air_fetch8): air as backboardd's driver, 0 resets; air10 (stutter timing, Isqr back, kernel 0183)
- Boot: payload-metal16 + drop-air9 (air.allow with backboardd.orig, abtest "0 air;replay 45 10"), ~5.5 minutes.
- 0 resets (222 lines); snapshots: Settings (General, Language & Region, Measurement System), the widget page (battery
  100%), App Library, lock screen: drawn right. Moving 46-50 fps with apps open. Frame pacing: 69% on time, 25% a
  refresh late, 5% later (air8's boot: 70/25/5): the "fluid but stutters" the user sees. No Control Center snapshot.
- GPU addresses: highest 0x5e89b500 after ~5.5 minutes (1.5 GB) with no poster process starting over; air7's boot 13 GB
  in 25 minutes (PridePosterExtension, 265 MB a start). 32 GB last an hour or two.
- **air10**: (1) Isqr pipelines out of quarantine, pipeline guard off unless SWEET_AIR_GUARD / air_guard=1; (2) frame
  timeline: frames more than 20 ms apart put down to the GPU (>= 14 ms executed->done), our encoding (>= 8 ms
  commit->executed), the late commit (>= 18 ms after the previous commit) or the rest; "air10 10s" counts, up to 8
  detailed lines a 10 s (kernel clock); (3) kernel 0183: GPU address ranges back in a list at unmap, out again 30 s
  later (exact size, else split); every address-space update preceded by LOCK(whole space) + FLUSH_MEM (Linux's
  panfrost_mmu_enable sequence); a line every 2048 ranges; boot-args sweetmalivareuse=0 / sweetmaliflush=0.
  payload-metal17 (scripts/mk17.sh), and payload-metal17-noreuse with both off as the way back.

### 2026-12-06 13:45 — air10 observed (air_fetch9, payload-metal17): address reuse breaks the picture; kernel 0184
- Boot: payload-metal17 (0183 on: GPU addresses reused 30 s after unmap, LOCK 2^64 + FLUSH_MEM before each update) +
  drop-air10. The user's photos: big black boxes over the home screen, icons and labels misplaced, stale tiles in the
  lock screen's wallpaper, fine stripes (moire) over the wallpaper, a doubled home indicator, "flashes and blurred,
  pixelated text" going back home from the App Library.
- Kernel: 661 chains "ended with status 0x51" (INSTR_INVALID_ENC: an instruction encoding the shader core does not
  know -- code fetched from the wrong page), "MMU irq 0, fault 0": no page fault, the pages were mapped. 267 of the 404
  chains are found in the air chain log: window-server fragment chains (828x1792, d25-d46), at low, reused addresses
  (0xab5f600, 0x10b4f600, ...). The first came ~4 s after the replay started, about 30 s after the first ranges went
  back to the list. In air8/air9 (no reuse) not one fault: nothing still pointed at a closed buffer.
- Reading: the GPU went on using old mappings of reused addresses (a stale TLB): 0183's LOCK covered 2^64 bytes, and
  kbase never locks more than 2^48 (LOCKADDR size field 14..47) -- likely ignored, and the region flush with it.
- air10's frame timeline (distorted by the faults): 2910 frames, 871 over 20 ms apart (30%): the commit late 144, our
  encoding 141, the GPU 489, the rest 97. Before the first fault our encoding led (10-29 ms with 13 passes, 45-65 draws).
- **0184**: tlb_test() at bring-up tries five ways (UPDATE alone, 0183's, LOCK 2^35 + FLUSH_MEM / FLUSH_PT / UNLOCK) on
  their own addresses (a job through an address on page A, the entry moved to page B, the way, a job again: which page
  it reached); the first working way runs before every update; addresses are reused only when UPDATE alone and 0183's
  way reached the old page and that way the new one. Simulated both ways round (a GPU ignoring the 2^64 lock: way 2
  chosen, reuse on; a GPU whose UPDATE refreshes: reuse off). payload-metal18 when the kernel is in.
- Meanwhile: payload-metal17-noreuse with drop-air10 tells whether the moire is the Isqr pipelines (air10 draws them
  again) and gives clean timing.

### 2026-12-06 14:00 — air10 on payload-metal17-noreuse (air_fetch10): no more 0x51, the Isqr draws hang; air11
- Boot: payload-metal17-noreuse (sweetmalivareuse=0 sweetmaliflush=0) + drop-air10, ~7 minutes.
- **0 chains ended 0x51**: air_fetch9's invalid instructions came with the address reuse (0183) -- 0184's test decides.
- **35 hangs**, every one with 0182: MMU irq 0x1, AS0 fault 0x1c2 / 0x20001c2 = translation fault level 2 on an
  instruction fetch, always at **0x6970000** -- inside backboardd's 128 MB tiler heap (0x1000000-0x9000000), past its
  32 MB of backing (0181). Hung batches: 828x1792 main passes (d18-d48, pool p1/1). The only user-space change from air9
  that draws something: the Isqr pipelines out of quarantine (air10). air3 saw the same pipelines hang the GPU every
  frame before any other fix. Not the stale blend descriptors (air8 holds, 8 written).
- Snapshots (one pixel in 4): home, lock screen, transitions drawn right; no Control Center.
- Late frames (first 8 lines a 10 s, 200 in all): our encoding 89 (8.6-20 ms for 13-16 passes, 46-114 draws: ~0.2 ms a
  draw on the CPU), the GPU 56 (14-37 ms executed->done, 11-16 passes, 55-107 draws), the commit late 36, the rest 19.
  Totals: 3607 frames, 1039 over 20 ms apart (29%). Display: copy ~3 ms, scan wait ~5 ms a frame, 0 missed.
- **air11**: the shipped quarantine (Isqr) applies without the guard; the guard (new-pipeline waits) and its learned
  lists only with SWEET_AIR_GUARD; up to 4 quarantined pipelines' NIR dumped; the two air libraries' load addresses
  printed once ("air11: images"), for the PRF samples of the next look at the encoding cost.

### 2026-12-08 10:30 — air11 observed (air+fetch11, payload-metal18): the hangs are blend shaders past 4 GB; air12
- Boot 835C52D2: payload-metal18 (kernel 0184) + drop-air11 (abtest.drop-air11 written 2026-12-06 12:58), backboardd.orig
  pid 55 on air ("air11: images": libsweet-air 0x10c92c000, libsweet-air-metal 0x10a584000).
- **0184's TLB test**: all five ways (UPDATE alone, LOCK 2^64 + FLUSH_MEM, LOCK 2^35 + FLUSH_MEM / FLUSH_PT / UNLOCK)
  reached the new page; "LOCK 2^35 + FLUSH_MEM before each update; GPU addresses never handed out again (the test did
  not show the stale TLB that a working way fixes)". The bring-up test does not reproduce air_fetch9's 0x51.
- **23 GPU hangs** (kernel 819-876 s; backboardd's buffers from 759 s), every one with 0182: MMU irq 0x1, AS0 fault
  0x1c2 / 0x20001c2 (translation fault **level 2**, instruction fetch) at **0x185e0000**; slot 0 on an air fragment
  chain (828x1792, f54, d36-d42, p1/1), slot 1 idle. (log-area's other fault lines, 0x1c3 at 0x2189e0000 /
  0x218430000 / 0x215b00000, are an older boot's: the area is a ring, this boot runs from its "SWEET FB: AppleCLCD" line.)
- **Cause, from the hang file's buffer history** (sweet-drm, 638 ranges): backboardd's first buffer above 4 GB at
  813.7 s (h678, 0x1000f0000); **h715, a 4 KB executable buffer (flags 0) at 0x1185e0000, made at 819.461 s**; the first
  hung chain started at 819.485 s. 0x185e0000 is that address without its upper 32 bits. Bifrost's BLEND descriptor
  holds only the low 32 bits of a blend shader's address (and of its return); the GPU takes the upper 32 from the
  fragment shader's. Mesa relies on it (pan_cmdstream.c panfrost_emit_blend: "The blend shader's address needs to be at
  the same top 32 bit as the fragment shader. TODO: Ensure that's always the case." -- an assert, gone in release
  builds); Linux's panfrost meets it because its GPU address space ends at 4 GB ("4G enough for now"); kbase keeps
  executable memory in an EXEC_VA zone of at most 4 GB. Ours is one 32 GB space for every process, never reused: some
  minutes into a boot (here 13.5) new executable buffers land above 4 GB while older shaders are below. Explains, with
  one cause: "only the first air window server of a boot is clean" (air2-air5: later ones ran past 4 GB); the "Isqr"
  hangs "by content" (draws with blend shaders: the quarantine never helped, air11 hung with it on); air10-noreuse's
  0x6970000 (likely a blend shader at 0x106970000 -- not checked, air_fetch10 is not here); air7's level-3 faults at old
  0x2_xxxx addresses possibly too (not checked) -- air8's eight descriptors and kept executable buffers may have only
  made it rarer. air_fetch9's 0x51 with 0183's reuse may be the same thing landing on mapped data (no fault, invalid
  encoding) rather than a stale TLB: open.
- 0x219f0000-0x21a00000 given to h241 (closed 779.46 s) and again to h333 (780.72 s): 0173's kept buffers (per client,
  same size, still mapped, zeroed), not 0183's reuse. 0173 matched by size only: an executable request could get a
  data buffer's address and the other way round (fixed in 0185).
- Quarantine on (air11): 5329 draws not rasterized in the boot. Frames (air10 lines, pid 55): 1567, 409 over 20 ms
  apart (26%): commit late 58, our encoding 199, the GPU 151 (hang frames included). Kernel calls: up to ~13000
  SUBMITs / 10 s on the render thread, ~0.2 ms each with the ahead-limit waits (sweetmaliahead=64) inside.
- **air12** (one boot, three changes):
  1. **Kernel 0185** (xnu/patches/0185-mt6768-mali-exec-window.patch): buffers made without PANFROST_BO_NOEXEC get
     addresses from 0x700000000-0x800000000 (one 4 GB-aligned block: every blend shader shares its fragment shader's
     upper 32 bits), none across a 16 MB boundary (Linux's panfrost_gem.c: "Executable buffers cannot cross a 16MB
     boundary as the program counter is 24-bits"); everything else from below 0x700000000 (28 GB). 0173's kept buffers
     go only to a CREATE_BO of the same kind, 0183's reuse takes ranges from the same part. Window used up (65536
     ranges): executable buffers from the rest again, with a line. Lines: "the first executable buffer at 0x700000000
     (0185 ...)", the 2048-range line ends "executable (0185): N MB of 4096, M ranges". Allocator tested on the build
     machine (extracted with stubs: window, 16 MB rule, fallback, reuse by part); the patch applies after 0001-0184
     (the rebuilt sweet_mali.c / SweetMali.cpp match the series' blob ids af47759 / 1075eca). payload-metal19 =
     repayload payload-metal18 + that kernel, `--expect "0185: executable buffers"`.
  2. **patch-air.py (air12)**: in panfrost_emit_frag_shader_meta (v7) every blend shader is compared with the fragment
     shader's upper 32 bits; where they differ (an older kernel) that target's descriptor is "off" instead of a GPU
     hang. sweet_air_exec_stats -> "air12 10s: N draws with a blend shader, M of them in another 4 GB ..." and once
     "air12: the first blend shader at 0x..., its fragment shader at 0x...: the same 4 GB" (0x7........ with 0185).
  3. **air-quarantine.txt** empty (comments only): the Isqr draws are back (possibly the missing Control Center glyphs
     and battery outline of air3's photos: to be seen).
- Round plan: upload; xnu.yml and air-ios.yml by hand (runner macos-15-intel; cancel the push-started twins);
  drop-metal.yml with metal2_run = the last green metal2 run, air_run = the new air-ios run, panvk_run empty (the
  phone's stays), abtest "0 air;replay 45 10", name drop-air12; payload-metal19 as above. Boot payload-metal19 +
  drop-air12 and use the phone **at least 20 minutes** (past the 13.5 minutes at which air11's boot crossed 4 GB:
  apps, widget page, Control Center, switcher, posters) before the fetch. Read: "first executable buffer" line;
  "did not end in 2000 ms" and 0182 fault lines (expected none on instruction fetch); "air12 10s" (M = 0) and the
  first-blend line (0x7....... both); air10 late-frame counts; photos of Control Center / battery / switcher.
- Next after air12: GPU addresses still run out (data 28 GB, never reused; posters ~265 MB of heap VA a start) -- reuse
  for data ranges with 0185's split, or smaller heap reservations; then the encoding cost (~0.2 ms a draw).

### 2026-12-08 14:00 — air12 first try observed (air+fetch12, payload-metal19): 0185 alone, no hang; drop not installed
- **The drop was not installed** (observed, sweetboot.log): "dropbox generation 1796734948 already applied". The
  packer used this time (tools/sweetboot/pack-dropbox.py, copied to the PC) writes the generation in **seconds**;
  every earlier round's packer wrote **milliseconds** (1796561660765 = drop-air11, the value in
  /var/sweet/applied.gen), and sweet-boot.c installs only `generation > applied`. So this boot ran **kernel 0185 with
  drop-air11's userland**: air11 Mesa (no air12 check, no "air12" lines) and air11's quarantine (2 Isqr lines,
  "4 pipelines quarantined ... not rasterized"). Fixed: pack-dropbox.py writes `int(time.time() * 1000)`.
- Kernel (log-area, boot from "SWEET FB: AppleCLCD", ~1880 s): "the first executable buffer at 0x700000000 (0185 ...)";
  400 "256 chains" lines, **all "0 faults, 0 resets"**; no "did not end" line; longest chains ~12 ms. One 2048-range
  line: "4802 MB of 28656 used up ... executable (0185): 4 MB of 4096, 69 ranges" -- data past 4 GB with no fault,
  where air11 hung from 13.5 minutes on.
- Air (sweetair.log, backboardd.orig pid 55, the 1225 lines after air+fetch11's end): 40 periods, 1503 s; **0
  "took ... ms from -commit to done", 0 "buffers over 1.5 s"** (air11's boot: 24 hangs, 83 buffers over 1.5 s in
  1033 s). No backboardd crash in the kernel log (CRASH lines: PridePosterExten 9, AegirPoster 4, assetsd 3,
  Preferences 1 -- as before). Frames (air10): 4216, 1023 over 20 ms (24%): commit late 143, our encoding 775, the
  GPU 100, the rest 5 -- the encoding cost stays the main item.
- Reading: with every executable buffer in one 4 GB block, the blend shader / fragment shader split cannot happen,
  and the hangs went with it, Isqr still quarantined (observed for this boot; one boot, so not yet "never").
- Next (no CI needed): repack the same drop-air12.zip with the fixed packer (milliseconds), boot payload-metal19
  again: this time air12's Mesa check ("air12 10s ... 0 of them in another 4 GB") and the empty quarantine (Isqr
  draws back) are the test; same reading list as in the entry above.

### 2026-12-08 14:50 — air12 observed (air+fetch13, payload-metal19 + drop-air12): no hang, Isqr back
- Drop installed (sweetboot.log): "dropbox generation 1796736958871 ... 14 file(s) installed, 0 problem(s)" with the
  millisecond packer; air-quarantine 2897 bytes (the comments-only one): "air4: 0 pipelines quarantined".
- Kernel (log-area, ~1158 s): "the first executable buffer at 0x700000000 (0185 ...)"; 187 "256 chains" lines, all
  "0 faults, 0 resets"; no "did not end"; no 2048-range line this boot. CRASH lines: PridePosterExten 8, assetsd 3,
  contextstored 1 (no backboardd).
- Air (backboardd.orig pid 213, its 742 lines; air until 1157 s): "air12: the first blend shader at 0x7001c0000, its
  fragment shader at 0x7000d0480: the same 4 GB"; 20 "air12" periods: 4134 draws with a blend shader, **0 in another 4
  GB**; **0 "from -commit to done", 0 buffers over 1.5 s, 0 draws not rasterized** (Isqr draws rasterized again, no
  hang). Frames (air10): 2114, 269 over 20 ms (12.7%): commit late 94, our encoding 83, the GPU 89, the rest 3 (the
  0185-only boot: 24%, encoding 775 of 1023; a different, shorter use, so not yet a measured encoding gain).
- Reading: the hangs of air4-air11 are closed by 0185 (two boots, ~45 min of air, 0 hangs); air12's check is the
  safety net and counted 0. To be seen in photos: Control Center glyphs, battery outline (Isqr draws).
- Next: (1) data GPU addresses never reused (28 GB; ~4.8 GB in 12 minutes in the 0185-only boot) -- a long session
  will run out: reuse for data ranges below 0x700000000 only, with 0184's TLB handling; (2) the encoding cost
  (~0.2 ms a draw: PRF offsets in libsweet-air / libsweet-air-metal).
- **User (air12 boot, 3 photos): "fluid but you see nothing, it does strange things"**: lock screen wallpaper in
  vertical bands, "Swipe up to open" on a sharp unblurred rectangle; battery widget a cyan square (no material, no
  ring); App Library only its search field (no folders, no icons). The air snapshots agree (decoded one pixel in 4):
  fetch13 pid 213 -- lock screen black but for the camera button, home right; fetch12 (0185 + air11 userland, Isqr
  quarantined) pid 55 -- App Library search field only, several black frames. Earlier snapshots (pid 285, 2026-12-05,
  air8 era; air9's) drew App Library and lock screen right. So it came with 0185 or with air10/air11's userland
  (guard off since air10): not yet told apart (air11's own boot has no App Library snapshot). Not Isqr (quarantined in
  fetch12) and not air12's check (0 targets turned off).
- Next boot, no build: payload-metal18 (kernel 0184) with the drop-air12 userland already installed (air12's check
  turns a split blend target off instead of a hang): App Library / lock screen / widgets right -> 0185 is the cause;
  still wrong -> the userland since air10.

### 2026-12-08 15:20 — payload-metal18 + drop-air12: drawn right again -> 0185 draws wrong; kernel 0186
- User: with payload-metal18 (kernel 0184) and the same installed drop-air12 "everything shows again". So the wrong
  drawing of the air12 boots comes from 0185, not from the userland since air10.
- 0185 changed two things: (a) executable addresses at 0x700000000+ (bit 34 set in every shader address); (b) 0173's
  kept buffers handed out by kind: a closed 4 KB executable buffer (Mesa's per-batch blend-shader BOs, flags 0; 111 in
  air_fetch11's history against 1815 NOEXEC ones) went straight to the next executable CREATE_BO with its address --
  new code where the GPU had just run other code. Before 0185 such a buffer mostly went to a data buffer. Which one
  draws wrong is not known (guess: (b), a stale shader at a reused address; (a) possible if something keeps fewer
  address bits for code).
- **0186** (xnu/patches/0186-mt6768-mali-exec-low.patch), boot-arg sweetmaliexec: 2 (default) executable buffers from
  0x1000000-0x80000000 (upper 32 bits 0, as on Linux), the rest from 0x80000000 up, an executable CREATE_BO never
  takes a kept buffer (always a new address), any other takes one of its size (0184); 3 = that layout with 0185's kind
  matching; 1 = 0185; 0 = 0184. Window used up (32512 ranges): from the rest again, with a line (air12's check then
  turns a split target off). Allocator extracted and tested on the build machine (all four modes, default, 16 MB rule,
  fallback, reuse by part, layout fixed once addresses went out, the kept-buffer choice); applies after 0185.
- Round: xnu.yml (macos-15-intel) -> payload-metal20 = repayload payload-metal18 + kernel `--expect "executable buffers
  (0186)"`, and payload-metal20-x3 with `--set sweetmaliexec=3`. drop-air12 stays installed (no drop). Boot metal20:
  App Library / lock screen / widgets right and no hang -> done; then metal20-x3 once: wrong -> (b) was the cause,
  right -> (a).

### 2026-12-12 16:50 — payload-metal20 and payload-metal20-x3 built (kernel 0186)
- Kernel: xnu run 48128825895 (workflow_dispatch, 2026-12-08, the one after a28ebfc = 0186), xnu-kernel artifact;
  kernel.development.sweet sha256 707f8f15ab477ee690476c332ab0ad2ab4f11f5bc0d67eb853c09424505fb1ff (as its SHA256SUMS),
  contains "executable buffers (0186)".
- `repayload.py payload-metal18.bin KERNEL payload-metal20.bin --expect "executable buffers (0186)"`:
  16812928 bytes, sha256 5ddb8b5266dd4c07959f2b5eb59b5065946c9c73d6df6b8483c163b3c07b4b99; ADT (12916 bytes) and
  boot-args of metal18 unchanged (sweetmaliexec not set: default 2). The user's payload-nuovo.bin (2026-12-09) is the
  same file byte for byte.
- payload-metal20-x3.bin: the same with `--set sweetmaliexec=3`: sha256
  f8f9abf3b5ab356e5f5a5b43a04c531cc9cd893942e9103d44d749a76ce11c91.
- No new drop (drop-air12 stays installed). Boot metal20, use the phone at least 20 minutes (App Library, lock screen,
  widget page, Control Center, switcher, posters), then photos + fetch + log-area. Read: "executable buffers (0186):
  sweetmaliexec=2" line; no "did not end", no instruction-fetch 0182 faults; "air12: the first blend shader at 0x..."
  with both addresses below 0x80000000, "air12 10s ... 0 of them in another 4 GB". If drawn right: one short boot of
  metal20-x3 (wrong -> 0185's kind matching / reused executable addresses was the cause; right -> the 0x7... addresses).

### 2026-12-12 17:20 — payload-metal20 observed (air_fetch14 + log-area): 0186 draws right, no hang
- Boot (kernel log from "SWEET FB: AppleCLCD", ~1290 s; air backboardd.orig pid 55, boot 23F1AF13): "executable buffers
  (0186): sweetmaliexec=2 -- from 0x1000000-0x80000000, the rest above"; "the first executable buffer at 0x1000000".
  drop-air12 already installed (generation 1796736958871 "already applied").
- Kernel: 338 "256 chains" lines, **all 0 faults, 0 resets**; no "did not end", no 0182 fault line; GPU 822 MHz;
  longest chains ~20 ms. CRASH lines: PridePosterExten 24, assetsd 20 (as before); no backboardd / SpringBoard.
- Air: "air12: the first blend shader at 0x11c0000, its fragment shader at 0x10d0480: the same 4 GB"; 8 "air12 10s"
  periods, **0 draws in another 4 GB**; 0 "from -commit to done", 0 quarantined, 0 draws not rasterized (Isqr back).
- Snapshots (8, 07:57-08:02 on the phone's clock, one pixel in 4): App Library with its folders and icons, home with
  widgets and dock, lock screen with date, clock and blurred wallpaper -- all drawn right (air12/0185 boots: App
  Library search field only, lock screen black). So 0185's wrong drawing is gone with 0186's layout.
- Frames (air10, 8 windows): 1922, 456 over 20 ms (24%): commit late 79, our encoding 97, **the GPU 273**, the rest 7.
- Next: metal20-x3 (which half of 0185 drew wrong) is optional: 0187 below avoids both. **0187** (from Scion's
  drivers/gpu/hakios.mali_va.h, olivia-hye/scion-greatlte, Mali-G71): every GPU buffer between 32 MB and 4 GB as Linux
  (Mesa assumes 32-bit: blend shader upper bits, workgroup storage must not cross 4 GB), addresses taken back at unmap
  but handed out by a walk that goes on from where it stopped (a freed address not given again at once) with one empty
  64 KB granule after each buffer; a range is free only after an AS UPDATE (0184: UPDATE alone refreshes), done with
  the job queue empty (Scion runs jobs one at a time; ours has the ahead queue). Closes the 28 GB never-reused limit.
- User (2026-12-12 17:19, metal20 boot): **the battery widget's ring is missing** (widget drawn, no ring). Not in the
  snapshots (none of the widget page). Isqr draws are rasterized again (air12), so not the quarantine; open.

### 2026-12-12 17:40 — kernel 0187: every GPU buffer below 4 GB, addresses handed out again
- xnu/patches/0187-mt6768-mali-low-reuse.patch (default sweetmalilow=1): 64 KB granules from 0x2000000 to 0x100000000
  (Linux's panfrost range), two walks (under 16 MB from 32 MB-2 GB, 16 MB and up -- tiler heaps -- from 2-4 GB), each
  going on from where it stopped and round again only at the top of its part; a range is free once sweet_mali_unmap has
  cleared it and updated the address space with the queue idle (GEM_CLOSE waits for the chains that named the buffer).
  Executable: not across 16 MB, never a kept buffer (0186). Full: from 4 GB up, none across a 4 GB line, with a line.
  Boot-args: sweetmalilow=0 (0186 as it was), sweetmaliguard=N, sweetmalivareuse=0. Method from Scion
  (olivia-hye/scion-greatlte, hakios.mali_va.h), none of its code.
- Tested on the build machine: allocator extracted (150000 random CREATE/CLOSE with this boot's sizes against a model:
  no overlap, bitmap = live buffers, executable under 4 GB and not across 16 MB, wrong/double frees refused; with 2.5
  GB alive nothing above 4 GB, one walk for all left 25 of 75000 at 2 GB); sweet_mali.c syntax-checked with clang
  (-Wall -Wextra -Wshorten-64-to-32, stub headers: no warning); the patch applies after 0001-0186 (sweet_mali.c blob
  8124889).
- Round: upload; xnu.yml by hand (macos-15-intel), cancel the push twin; payload-metal21 = repayload payload-metal20 +
  kernel `--expect "GPU addresses (0187)"`. No drop (drop-air12 stays). Use the phone **30+ minutes** (apps opened and
  closed, widget page, Control Center, switcher, posters) so a walk comes round. Read: the 0187 bring-up line, "TLB
  (0184): ... handed out again when the walk comes round", "a walk came round for the first time", the 2048-buffer
  lines (MB in use, frees), no "below 4 GB used up", no "did not end" / 0182 faults, "air12: the first blend shader"
  (both below 0x100000000), "air12 10s ... 0 in another 4 GB"; photos (widget page battery ring, Control Center,
  switcher). Way back: payload-metal20.

### 2026-12-12 17:31 — order of work (user): "finiamo una cosa alla volta, prima gpu poi il resto"
- GPU first, to the end; hardware only after. oosexgang/xnu-kernel-mtk-helio (Infinix Hot 20 x6826b: MT6768, Mali-G52
  MC2, MT6358, MT6631; MIT) has Wi-Fi, BT scan, real battery, SCP sensors on the same chips: the source for the
  hardware phase, ported piece by piece (their boot via boot_a/xnusys, read-only eMMC, TOML+overlay on xnu-8796.121.2
  differ from ours). For the GPU only their MT6768 clock table (mali_mhz=950 vs our 822 MHz) is of use now.
- User (2026-12-12 18:04): a code clean-up when everything is done. Agreed: a first clean-up at the end of the GPU phase
  (before the hardware), the full one before the flashable zip (see "Clean-up" in the next handoff).

### 2026-12-12 18:10 — payload-metal21 built (kernel 0187)
- Kernel from the manual xnu run after 8a98f36 (xnu.yml without Homebrew's gum), sha256
  33f49b21dff46df607c4ca2cbfc22dd21952f70b9a50ae0e68c41753bafe1eea, contains "GPU addresses (0187)".
- `repayload.py payload-metal20.bin KERNEL payload-metal21.bin --expect "GPU addresses (0187)"`: 16813264 bytes, sha256
  38d31173371411f878b20eacca00c98f422fd6af5ac343eb960ceb5432cc0cc7; ADT and boot-args of metal20 (no sweetmalilow:
  default 1). Way back: payload-metal20. Reading list: the 0187 entry above.
- User's photos (2026-12-12 18:08, phone clock 09:07; payload not stated, likely metal21 just booted): lock screen,
  home, App Library drawn right. **Missing**: the battery widgets' rings (icon, bolt and % drawn); in Control Center the
  Wi-Fi / Bluetooth glyphs (only their "off" slash drawn), orientation lock, screen mirroring (a small rectangle),
  flashlight, the Focus moon, the volume slider's speaker; drawn: airplane, AirDrop, camera, NFC, record, the sun,
  "Not Playing". Reading: what is missing is vector content -- CAShapeLayer paths (the ring is a stroked arc) and
  Control Center's CAPackage glyphs (shape layers); bitmap content draws. One cause, likely: CA's shape/path
  rendering on our Metal path. Next GPU item after 0187's check. Also fine diagonal stripes over blurred areas and the
  wallpaper in the photos: to be told apart from the camera's own moire (ask the user).
- User (18:10): the photos are payload-metal21; the diagonal stripes are not seen by eye (camera moire, not ours).
  New: **going back to home, the text turns grainy/pixelated for a moment**. air10's boot (0183 reuse) had "blurred,
  pixelated text going back home from the App Library"; to tell apart: does metal20 do it too? If yes, not 0187:
  candidates scaled layers sampled without filtering/mipmaps during the zoom (sampler translation in air), or CA's
  rasterized snapshots during the animation.
- User (18:11): metal20 does it too, going home from an app and from the App Library, only during the animation. So
  not 0187: a drawing matter of the zoom (scaled layers). Into the next drop with the shape layers.

### 2026-12-12 18:20 — payload-metal21 observed (air_fetch15 + log-area): 0187 up, no fault; the walk not yet round
- Kernel: "GPU addresses (0187): every buffer from 0x2000000-0x100000000 ..."; "TLB (0184): LOCK 2^35 + FLUSH_MEM before
  each update; GPU addresses below 4 GB (0187) handed out again when the walk comes round"; first executable buffer at
  0x2010000. 382 "256 chains" lines, all 0 faults / 0 resets; no "did not end"; one chain 131 ms (once), else <= 20 ms.
  **No 2048-buffer line and no "a walk came round"**: a short boot (~5 minutes of use), the reuse itself not yet run.
  CRASH: PridePosterExten 24, assetsd 16, PhotosFileProvid 4, fileproviderd 4, MobileSlideShow 3.
- Air (pid 55): "air12: the first blend shader at 0x9840000, its fragment shader at 0x3320a80"; 0 in another 4 GB, 0
  "from -commit to done". Frames 2199, 434 over 20 ms (20%): commit late 119, encoding 144, GPU 167, rest 4.
- Found: air is HakiOS-MTK's Metal driver at their main fa0e15f (2026-11-12). Their mali-native/ios27 branches
  (db32d08, 2026-11-22) carry ~4000 lines more in userland/src/metal + hakiosmetal.m (pipeline.cpp +878, texture.cpp
  +680, render.cpp +382; on Mesa's panfrost path: "a draw waiting only for its own pipeline", "backboardd's memory from
  2.3 GB to 0.47", "a sampler in every slot"), and moved on to a native Mali library and iOS 27 (25-29 fps swipes, CC
  up to 36). Candidate source for the shape-layer glyphs and the zoom; to be read before writing our own fix.
- Read of HakiOS-MTK db32d08 vs our pin (2026-12-12 18:30): not a drop-in (built for iOS 27 / arm64e and their native
  Mali library; Mesa's panfrost only as fallback). Clues for our two GPU symptoms: their 15 November notes "the icons'
  draws make no fragment, and CoreAnimation clips with the stencil" (shape/glyph masks: stencil clipping a candidate,
  depth/stencil always stored since), new logs of depth/stencil states, samplers (filters, mip filter, LOD range) and
  texture copies into A8/format-115 targets, and mipmaps made by the GPU. Static reading does not decide; next drop =
  those logs (ported into patch-air.py) + snapshots taken later in the boot (Control Center, widget page), with
  payload-metal21's long boot for 0187's reuse.

### 2026-12-12 18:50 — drop-air13 (diagnostics for the missing vector content and the grainy zoom)
- Seen in air_fetch14/15 (every boot): "!rwm surface texture: format 30, surface 'LA08' 162x126 ...: pixel format 30
  is not one this import can lay over a single linear plane" -- RG8 (luminance+alpha) IOSurfaces are not imported in
  place; import.cpp's copy-in road does take 30 (read-only), so not proof of a missing draw. The line is said once per
  kind, so how many LA08 surfaces there are is not known. Control Center / widget pipelines with "S1" in their labels
  (stencil) are built and known to finish; no stencil refusal in the logs.
- tools/air/patch-air.py air13_diagnostics (tools/air/README.md "air13"): depth/stencil states, passes with
  depth/stencil, samplers, mipmap requests, mask-format textures, R8/RG8 surface textures with their road. Anchors
  checked here against HakiOS-MTK fa0e15f (patch-air.py plugin ran clean).
- Round: air-ios.yml by hand (macos-15-intel), cancel the push twin; drop-metal.yml with metal2_run = the same metal2
  run as drop-air12, air_run = the new air-ios run, panvk_run empty, abtest "0 air;replay 45 10", name drop-air13,
  checks empty. Pack with the millisecond packer. Boot payload-metal21 + drop-air13, after the replay (~1 minute):
  Control Center open ~20 s, widget page ~20 s, home <-> app and App Library a few times; **30+ minutes in all**
  (0187's walk). Fetch + log-area.
- 2026-12-12 20:53: the air-ios run failed in "Tools": Homebrew builds no Intel bottles any more (Tier 3), "brew install
  meson ..." built OpenSSL, CMake (18 min), Python 3.15 from source and failed linking python@3.15 (idle3.15 exists).
  air-ios.yml and mesa-ios.yml: meson/ninja/setuptools/mako from pip, bison from its bottle, flex/pkg-config as the
  image has them, HOMEBREW_NO_INSTALL_UPGRADE (nothing installed is upgraded). Same reason as xnu.yml's gum.

### 2026-12-12 21:30 — drop-air13 observed (air_fetch16 + log-area, payload-metal21): 0187 reuse works; 4 suspects out
- Drop installed ("dropbox generation 1797105791121: 14 file(s) installed, 0 problem(s)").
- **0187 verified**: "GPU addresses (0187): a walk came round for the first time, after 689 buffers (873 MB in use, 322
  buffers freed); freed addresses are handed out again from now on" -- and 264 of the boot's 282 "256 chains" lines
  come after it, all 0 faults / 0 resets; no "did not end"; longest chains 20 ms (one 131 ms). CRASH PridePosterExten
  32, assetsd 16. Frames (air10): 1324, 231 over 20 ms (17%): commit 41, encoding 42, GPU 148.
- air13 (98 lines in this boot): **0 of ~24000 render passes had a depth or stencil attachment** (CoreAnimation 16 does
  not clip with the stencil: not the cause). One LA08 surface (162x126, format 30), made by the copy-in road (road 2):
  not the cause. 0 pipelines quarantined, 0 draws not rasterized: not the cause. Samplers: 4 (two nearest, two
  linear, mip filter none in all). Mipmaps asked 3 times (776x24 fmt 80/43, 512x16 fmt 80). Textures in A8 (fmt 1):
  CoreAnimation's CPU-made masks (text, shapes): 377x53, 5xx x 258, 86x39 ... (the 48 cut-off reached early).
- So the missing vector content is drawn by draws that run and are not refused: wrong output, not missing work.
  Lead: the glyphs missing in Control Center are the off-state ones drawn with vibrancy (pipelines "Bvcm" = vibrant
  colour matrix, "Bdso"/"Bdot"/"Bsap"... reading the destination); Scion's open bug on Mali-G71 is the same family
  (App Library folder tile flat gray, vibrantColorMatrix). The battery ring (green arc) is not obviously vibrant: open.
- GPU clock this boot: 822/823 MHz (796 sometimes). Whether this chip (Helio G81 Extreme) has a 950 MHz OPP is to be
  read from the phone's own table before any 950 test.

### 2026-12-12 21:50 — drop-air14 (census of pipelines + air_black)
- tools/air/patch-air.py air14_census_and_black (tools/air/README.md "air14"). Anchors checked against fa0e15f (plugin
  step ran clean); the census compiled and run on its own here (clang -Wall -Wextra, no warning).
- First run: /var/sweet/air.args "air_black=Bvcm,Tcma" (put into the drop folder as var/sweet/air.args before
  pack-dropbox): Bvcm = the vibrant-colour-matrix pipelines (Control Center's off glyphs?), Tcma...Lln = coverage/line
  pipelines (the battery ring's stroked arc?). Photos of Control Center and the widget page tell which come out black.

### 2026-12-12 21:55 — drop-air14 observed (air_fetch17 + photos): air_black=Bvcm,Tcma
- Drop installed (generation 1797108091773, 15 files). 15 pipelines built black (5 Tcma...Lln, 10 Bvcm). Census: 13
  windows of backboardd; the replay windows (12-16k binds) draw no Tcma; the Control Center / widget window (30 s, 3232
  binds) draws, beyond the home's: Tcma x4 (164/149/135/113), TimgBvcm_Isup/Icir, TmuaA2Xhf_IsrcM1_Isup 87,
  TimgA2S1Xhf_Isrc/IsrcM0/Icir, Tc3bA2S1Xhf_Idst, Tc33A2Xhf_IsrcM1 28, TimgA2Xhf_Icir; a 13 s window (widget page?)
  also Bpld (plus darker) and TcimBpld.
- Photos: Control Center's platters and round buttons came out black (Bvcm = the vibrant platters/circles, not the
  glyphs); the glyphs missing before are still missing, also where the background stays light (the volume slider's
  white part shows no black speaker); the widget page's battery ring did not come out black either; the "Edit" pill
  black. So the missing glyphs are not drawn by Bvcm/Tcma straight onto the screen: CoreAnimation likely draws them
  into an offscreen mask first and composites through the "...M1"/"S1" pipelines. Next, no build: repack with
  air_black=IsrcM1_Isup,Tc33A2Xhf_IsrcM1,Bpld,TimgA2S1Xhf_Icir (CC/widget-only composites; home untouched).

### 2026-12-12 22:10 — air_black=IsrcM1_Isup,Tc33A2Xhf_IsrcM1,Bpld,TimgA2S1Xhf_Icir observed (photos) + the likely cause
- Control Center: both sliders black (their fill and track are these composites), the sun drawn white on the black;
  in the media module a **black square where the play glyph goes**: the glyph's own composite draw runs, over the right
  place (the override writes rgb 0 over its whole quad), yet unblackened it shows nothing. Widget page: no change
  (ring still absent, Edit normal).
- Found in the pinned driver (HakiOS-MTK fa0e15f, userland/src/metal/recipes.cpp rwm_xm_blend_apply, called from
  pipeline.cpp and the warm-up): every CoreAnimation pipeline that blends inside its fragment shader
  ("draw.PBGRAXm_...", no B<mode> before Xm -- they read the target through [[color(0)]]) is given fixed-function
  premultiplied source-over, because "on the Mali that read gives 0 (run 342)". Exact for source-over only: the
  vibrant modes (vcm = vibrant colour matrix, pld = plus darker, dso, ...) compute their colour FROM the backdrop, so
  with the read taken away the glyph comes out as f(0) -- transparent. Fits every missing piece (off-state CC glyphs,
  volume speaker, Focus moon, the ring's track/arc), and the black square (the draw is there, its colour is not).
  Upstream later (15 November, iOS 27 path): "framebuffer fetch works on the Mali (run 90)".
- Test, no build: air.args "rwm_xm_blend=0" (the workaround off). Glyphs back and labels clean -> the fetch works on
  our stack: drop the workaround (or keep it only where needed). Labels/layers in black boxes -> the read gives 0 here
  too: make the fetch work in Mesa/air, or give these pipelines the backdrop another way.

### 2026-12-12 22:15 — rwm_xm_blend=0 observed (air_fetch19 + photos): the destination read is broken here too
- air.args "rwm_xm_blend=0" (generation 1797108968925). GPU fine (291 "256 chains", 0 faults/resets).
- Photos: the Control Center glyphs are still missing (Wi-Fi/BT slashes only, no torch, no moon, no speaker, no play),
  the battery rings still absent; new: the status-bar band at the top is black on the home screen and grey/white on
  the widget page, Control Center and App Library; the volume slider all white. So with the in-shader blends left as
  they are, their read of [[color(0)]] does not give the target's colour here either (as HakiOS-MTK's run 342): the
  workaround is right to exist, and the glyphs need a working read.
- Upstream since our pin (db32d08) has Bifrost v7 compiler fixes for silent miscompiles on the Mali-G52 r1:
  userland/tools/mesa/panfrost-v7-swz-h8.patch (an 8-bit instruction's halfword swizzle: SWZ.v4i8 has no encoding,
  "~0 shifted into the instruction's other fields on a build without assertions" -- wrong code, no fault) and
  panfrost-v7-b8csel.patch (8-bit csel as MUX.v4i8: a reserved encoding, fault 0x51). Neither is in our Mesa.
  Their 15 November note (iOS 27, same Mesa path): "framebuffer fetch works on the Mali (run 90: rwa_tint=4)".
- Plan air15: those two Mesa patches + a fetch test switch (air.args), then rwm_xm_blend=0 again.

### 2026-12-12 22:40 — air15: upstream compiler fixes + the fetch test
- User (22:13): "se sai che ci sono altre correzioni mettile gia". Read HakiOS-MTK fa0e15f..db32d08 for fixes on our
  path (Mesa 25.0.7 panfrost, Mali-G52 r1, iOS 16): taken swz-h8, b8csel (Mesa patches, tools/air/mesa-fixes/) and
  77b07a2's sampler in every declared slot (air_metal.c). Not taken: 2d17f95 (native library only), 274cb80 (a pass
  into a mip level: iOS 27's glass; our blurs draw right), ddb89cb (shrink_decided for every stage: the function is not
  in our pin), the invalidate patch and discards (iOS 27 memoryless targets; c562659/614cc45 went back and forth).
- Plus air.args "air_fetchtest=1" (their rwa_tint=4) in air_to_nir.c store_output.
- Checked here: patch-air.py mesa step dry-run on the pinned air_metal.c/air_to_nir.c (other Mesa files skipped: no
  Mesa tree here, archive.mesa3d.org is not reachable from this machine), plugin step clean. The two .patch files are
  theirs for the same Mesa 25.0.7 (their mk-mesa.sh VERSION=25.0.7); CI's patch step is the check.
- Round: air-ios (macos-15-intel), drop-metal name drop-air15. Boot A: air.args "rwm_xm_blend=0" -> glyphs and the
  status bar right = solved. Else boot B (repack only): air.args "air_fetchtest=1" -> photo: graded reds = the read
  works (look elsewhere), flat red = it reads 0.

### 2026-12-12 22:35 — air15 observed (user's words, no photos yet)
- Boot A (rwm_xm_blend=0, with swz-h8 + b8csel + sampler-in-every-slot): "come prima" -- the glyphs still missing.
  So the two compiler fixes do not bring the destination read back.
- Boot B (air_fetchtest=1): "tutto rosso". To be told: flat red everywhere (the read gives 0) or icons/glyphs a lighter
  red than the wallpaper (the read works). Asked for a photo.
- Next: read Mesa 25.0.7's panfrost framebuffer-fetch path (Bifrost LD_TILE and its conversion descriptor:
  load_rt_conversion_pan / the RT-conversion sysval, the shader key's rt_formats) against what air does: the
  Mesa archive is not reachable from this machine, asked the user to download mesa-25.0.7.tar.xz to Downloads.
- air_fetch20 (boot B, air_fetchtest=1): the three snapshots are raw BGRA (0,0,255,255) in every kept pixel. Not
  decisive as built: the test's 0.5 red goes through the hardware blend (source-over: CoreAnimation's B pipelines and
  rwm_xm_blend's), so layers saturate to 255 whether the read works or not. A decisive form needs blending off with it
  (next build: air_noblend=1 beside air_fetchtest=1 and rwm_xm_blend=0 -> flat 128 = reads 0, steps 128/192/224 =
  works). Boot A's black status-bar band with rwm_xm_blend=0 already points to "reads 0" (an in-shader source-over
  with dst 0 writes the layer's transparent part black).

### 2026-12-12 22:50 — air16: the decisive fetch test + Mesa-side logs
- Read Mesa 25.0.7 (user's tarball, sha 592272df...) on the Bifrost fetch path once more: air_to_nir's [[color(n)]]
  -> load_output (fb_fetch, location DATA0+n) and air_metal.c's nir_shader_gather_info before create_fs_state ->
  outputs_read and uses_fbfetch_output set; bifrost_preprocess_nir -> bi_lower_load_output -> load_rt_conversion_pan
  (sysval RT_CONVERSION, uploaded from batch->key.cbufs[rt]->format, else memory format NONE) + LD_TILE, which waits
  on slot 7 (ELDEST_COLOUR, bi_schedule.c; wait_7 into the RSD when in the first clause); can_fpk is off when
  outputs_read is set (lib/pan_shader.c). No NIR pass after the create calls gather_info again (checked). No culprit
  on paper; three candidates left that only the phone can tell: the conversion descriptor (NONE / wrong format), FPK
  allowed at the draw (earlier fragments killed: the read sees the clear), the wait. air16 logs all three.
- air16 (patch-air.py): air.args "air_noblend=1" in rwm_xm_blend_apply (all pipelines, warm-up included) and
  air16_mesa_logs (rt conversion uploads, fetch shaders as compiled, draws reading their targets).
- Checked here: Mesa 25.0.7 + patch-mesa.py + patch-air.py mesa step on a real tree: all anchors found; the changed
  files (pan_cmdstream.c v7, pan_shader.c, bifrost_compile.c, bi_lower_swizzle.c) compile natively (Linux, gcc,
  -Werror set of Mesa's meson, a stub sys/sysctl.h for our pushubo switch). Plugin step clean.
- Round: air-ios, drop-metal name drop-air16. One boot with air.args "air_fetchtest=1 air_noblend=1 rwm_xm_blend=0"
  (photo of the home + fetch + log-area), then the normal boot again without air.args.

### 2026-12-12 23:20 — air16 observed: the fetch reads real values; air17 asks whether it sees its own pass
- User's photo (23:00, air_fetchtest=1 air_noblend=1 rwm_xm_blend=0): uniform bright red. air_fetch21: the air
  snapshots (sweetair-shot-3DAC2CE0-217-0/1, surface 2 828x1792) are BGRA (0,0,255,255) in all 92736 kept pixels.
  With hardware blending off a read of 0 gives exactly 128 red; 255 (and alpha 255) means 0.5 x what was read + 0.5
  grew over the frames: THE READ RETURNS REAL VALUES. HakiOS-MTK's "the Mali read gives 0" does not hold here as such.
- air16 lines (pid 217): rt conversion rt 0 size 32, format 54 = PIPE_FORMAT_B8G8R8A8_UNORM, 828x1792 with 2 cbufs
  (26) and 720x1604 with 1 (6, the panel copy), descriptor 0x010ed000 (register format F32, a BGRA8 memory format):
  right. Fetch shaders: reads 0x1, fbfetch 1, fpk 0, wait_6 0 wait_7 1 (LD_TILE waits for the eldest colour), 32
  registers. Draws: fpk 0, kill/update 2 (weak early, nothing to test), reads dest 0 (blending off as asked);
  enabled 0x1 (17), 0x2 (2: a shader reading target 0 in a draw that writes only attachment 1), 0xff (4, panel).
- So the three suspects are cleared. What is left: a pass loads the previous frame, so the test proves only that the
  read sees the PRELOADED picture; rwm_xm_blend=0's black status bar (an in-shader source-over over 0) says it does
  not see what earlier draws of the same pass wrote. air17: air_forceclear=1 (no preload, each batch from 0) makes
  the test answer exactly that, plus per-combination logs of the batches with a fetch (preload, valid, clear, read).
- Checked here: Mesa 25.0.7 (re-extracted clean from the user's tarball) + patch-mesa.py + patch-air.py mesa step:
  all anchors found; pan_job.c, pan_cmdstream.c (v7), pan_shader.c, bifrost_compile.c, bi_lower_swizzle.c compile.
- Round: air-ios, drop-metal drop-air17. Boot 1 (test, phone not usable): "air_fetchtest=1 air_noblend=1
  rwm_xm_blend=0 air_forceclear=1" -> fetch + log-area. Boot 2: "rwm_xm_blend=0" -> photos (home with the status bar,
  Control Center, widget page) + fetch + log-area: the air17 lines in the configuration that shows the bug.

### 2026-12-12 23:50 — air17 observed: the fetch works; the second colour attachment is the lead -> air18
- Boot 1 (air_fetch22, "air_fetchtest=1 air_noblend=1 rwm_xm_blend=0 air_forceclear=1", pid 212): the air snapshots
  hold reds 128, 191, 223, 239 (alpha the same) inside batches with nothing preloaded -> the fetch sees the earlier
  draws of its own pass. With air16 (it sees the preloaded picture) THE FRAMEBUFFER FETCH WORKS on our stack.
- Boot 2 (air_fetch23, "rwm_xm_blend=0", pid 55): as before (user: same as the earlier rwm_xm_blend=0 photos).
- What the air17 lines show: CoreAnimation's passes have TWO colour attachments, both BGRA8 (54), the second as large
  as the first (828x1792 screen passes; 64x64, 128x64, 517x290, 144x182... offscreen ones), and its fetch shaders
  read one and write the other (reads 0x2 writes 0x1; reads 0x1 writes 0x2; reads/writes 0x7 with 2 attachments, the
  third read as NONE 0x0005f0e7). Batches: "clear 0x3fc" when attachment 0 clears (every attachment cleared with its
  colour), "clear 0 preloaded 0x3" when it loads (attachment 1 preloaded with what the last pass left). One format
  404 (416x899) attachment 0 seen.
- The pinned plug-in (render.cpp rwm_render_color) keeps attachment 0's load action for all attachments. Metal starts
  each attachment as its own descriptor says. HakiOS-MTK's later driver has each attachment's own load/store action
  (rwa_draw.color_actions, November). -> air18: the same for our Mesa path (rwa_draw.sweet_clear_mask), passes of
  more than one colour attachment only, air.args air_actions=0 to go back; plus "air18: pass ..." lines (formats,
  sizes, load/store actions, storage mode of each attachment, once per kind).
- Checked here: both patch steps run on a clean Mesa 25.0.7; air_metal.c, render.cpp, draw.cpp syntax-clean (stub
  Apple headers); Panfrost files compile.
- Round: air-ios, drop-metal drop-air18. Boot A (no air.args): photos CC, widget page, home. Boot B (air.args
  "rwm_xm_blend=0"): same photos. Fetch + log-area of both.

### 2026-12-13 00:30 — air18 observed: no change; air19 tests the second attachment directly
- User (boot B only, rwm_xm_blend=0): "uguale a prima". air_fetch24 (pid 215): "air18: each colour attachment's own load
  action on"; the passes: attachment 1 is ALWAYS DontCare-loaded (store DontCare in the 776x24 strips, Store in the
  others), BGRA8 (80); attachment 0 BGRA8 or BGR5A1 (43: 416x899 and 776x24). So what attachment 1 started with never
  mattered, and air18 is right but not the cause (kept: Metal's semantics).
- The labels, read with the "blend:" lines and the warm-up recipes (rwr lines: label -> functions): A2 = two colour
  attachments; S1 = draws into attachment 1 only (a0 write mask 0: PBGRABsovXm_TimgA2S1Xhf_Ialp, TcmaA2S1LlnXhf...);
  M1/M0 = a mask from attachment 1/0 (PBGRABsovXm_TcimA2Xhf_IsrcM1: a0 source-over); TatcA2S1Xhf = path_blit_vert +
  attachment_clear_frag (clears a1); most others the fixed_frag_lph_cph uber-shader with function constants.
  rwm_xm_blend forces source-over on PBGRAXm_ pipelines whose a0 does not blend: with the fetch working, harmless for
  most, and the A2 pipelines that matter here draw into a1.
- air14's black test (a black SQUARE where the play glyph is) fits a mask that reads 1 over the whole quad, or a
  glyph drawn into a1 with alpha 1: the S1/M1 path is the suspect. Not provable from the logs.
- air19: mtltest-airmrt, eight exact tests of that path through air (both written; a1 read in-pass, after a load, as
  half; a0 -> a1; a1 alone blended; a1 alpha as mask; a1 over a0); and Panfrost's per-label lines (reads, writes,
  blending, targets, textures) for CoreAnimation's own pipelines.
- Checked here: both patch steps on a clean Mesa 25.0.7; pan_cmdstream.c (v7), pan_job.c, pan_shader.c compile;
  air_metal.c, render.cpp, draw.cpp syntax-clean; the new mtltest code syntax-clean against stub Foundation/Metal
  headers (ARC, blocks, literals). The shaders are compiled by CI (xcrun metal).
- Round: air-ios (also builds mtltest), drop-metal drop-air19; one boot with air.args "rwm_xm_blend=0" and a root.cmd
  line "run /usr/local/bin/mtltest-airmrt"; Control Center and the widget page opened; fetch after 3 minutes.

### 2026-12-13 10:30 — rwm_warm=0 changed nothing; air20 ports HakiOS-MTK's uber-shader fixes
- User (09:51, drop-air18 with air.args "rwm_warm=0"): everything as before, the widgets' icons and Control Center's
  glyphs still missing. air_fetch25 (pid 55): no refusal, 0 quarantined; the 'LA08' 162x126 RG8 surface refused in
  place is copied in (road 2, re-copied on its seed): not the cause either.
- Online (user's request): nobody else with this; HakiOS-MTK's history (branches mali-native db32d08, ios27, devices)
  has the matching findings: 1bbe2d5 "framebuffer fetch works on the Mali (run 90)" (as air16/17); a8ad3e2 (the
  warm-up hands over a pipeline of the same label with other constants -- tested here with rwm_warm=0: not it); and
  5c1d6bd/157adaa: CoreAnimation 27's draws through the uber-shader fixed_vert_lph_spc made no pixel, because (a) a
  vertex input the constants turn off keeps its number and Panfrost indexes attribute descriptors by the input's base
  while writing only bitcount(inputs_read) of them (checked in Mesa 25.0.7: pan_shader.c attribute_count =
  attributes_read_count, pan_cmdstream.c emits i < attributes_read_count), (b) predicates computed through a phi or
  a select were not folded and (c) outputs whose predicate is false were written ([[point_size]] as 0).
- Here 41 of 137 recipes are uber-shader builds (fixed_vert_lph_spc + fixed_frag_lph_cph with constants): TcimBvcm,
  TcimBpld, TcimBdso, TmuaA2S1, TmuaA2Xhf_IsrcM1, Tc33A2S1Xhf_Idst... -- the vibrant/S1/M1 family. -> air20: the three
  fixes (patch-air.py air20_mesa), each with a switch off (air_nocompact=1, air_nopred=1) and lines that say when they
  acted. air19 (mtltest-airmrt, per-label lines) rides along.
- Checked here: both patch steps on a clean Mesa 25.0.7; air_metal.c and air_to_nir.c syntax-clean with Mesa's flags.

### 2026-12-13 11:00 — air20 observed (air_fetch26): it acts, nothing changes on screen; the uber pipelines' textures
- User (drop-air20, no air.args): "tutto uguale" -- Control Center glyphs, battery rings still missing.
- air_fetch26 (backboardd pid 211): `mtltest-airmrt` **8 of 8 PASS** (two colour attachments through air are exact).
  air20 acted: 14 fixed_vert_lph_spc builds had vertex-input holes ("2 elements now, 5 before (remap 0 -1 -1 -1 1
  -1)"); outputs switched off: fixed_vert_lph_spc locations 12 (PSIZ) and 32-35, fixed_frag_lph_cph DATA1/DATA2 (the
  40-line cap reached). No refusal, no fault.
- air19 per-label lines: uber-shader pipelines that should draw an image read three targets and have fragment texture
  slots 0-3 empty -- PBGRAXm_TimgBdsoA2Xhfn_Isrc, PBGRAXm_TcimBdsoA2Xhf_Icir, PBGRABsovXm_TmuaA2Xhfn_Isrc_Isqr,
  PBGRABsovXm_TmuaA2S1Xhf_Isrc_Isqr, PBGRABsapXm_TimgA2S1Xhf_Ixrg, PBGRABsapXm_TmuaA2S1Xhf_Ixrg_Isqr,
  PBGRAXm_TcimA2Xhf_Isqr: "reads 0x7 ... textures 0,0,0,0"; Apple-library pipelines of the same kinds show
  "textures 0,0,0,54" (their image at slot 3). The S1 uber pipelines: "writes 0x1, blend on 0x2" (they write colour 0
  while only attachment 1 is enabled). The line prints only slots 0-3, so an image bound higher is not excluded.
- Online (HakiOS-MTK, read in their repo today): 157adaa -- on iOS 27 fixed_frag_lph_cph was built with no constant
  at all ("every fc_has_image, the image count and the blend were zero, so no layer sampled an image") because the
  values arrive in a copy (MTLFunctionDescriptor's constantValues): fixed with copyWithZone: and setConstantValues:
  hooks and "!!fc" counts; same commit: null-texture samples give zeros, an unbound constant buffer reads zeros, AIR
  2.9 read_texture_2d. a135b47 -- fixed_frag_lph_cph reads its colour program's opcodes from bytes the static
  initializer writes from function constants; unfolded, every opcode stays a run-time value (60807 NIR instructions
  for one fragment stage). 1bbe2d5 -- iOS 27's generic pipelines (fc_generic) read their configuration from buffer 0;
  NaN LOD bias = 0. Our inject.c copy (fa0e15f) has none of the copy/descriptor-setter hooks.
- Our recorded constants for these pipelines (rwr lines) look complete (e.g. PBGRAXm_TcimA2Xhf_Isqr
  "0=50,1=50,8=2,b=1,c=1f,..."), so whether they reach the compiler at build time is what air21 has to log.
- Plan air21: port 157adaa's constant hooks and frontend pieces, a135b47, what applies of 1bbe2d5; log once per uber
  pipeline every texture/sampler resource (index, argbuf set, unused) and whether its binding is NULL at the draw (all
  slots), the constants that arrived and the folded output predicates.

### 2026-12-13 11:00 — rule (user): research online before every fix
- User: "ogni volta che c'e da ragionare o correggere studiati anche le cose online delle altre persone" and "devi
  sempre basarti su ricerche online per i fix quando serve, senza basarsi sempre su cose a caso". Written into
  AGENTS.md and HANDOFF.md (rewritten today for the air path) and into the user's own status .docx and handoff PDF.

### 2026-12-13 12:00 — air21: the constants never reached the compiler library; HakiOS-MTK's fix ported
- Found in air_fetch20-26 (all recipes put together, /home/claude/an21/rwr2.py in the agent's sandbox): of 147
  recipes, the 43 built from QuartzCore's own functions (26 fixed_vert_lph_spc + fixed_frag_lph_cph, the blurs,
  home_affordance, luma_boost) carry NO constant in any boot ("|fixed_vert_lph_spc|fixed_frag_lph_cph||"), and the
  recipe records exactly what the build was given (hakiosmetal.m rw_function_constants -> rwm_recipe_record). The
  hooks are installed ("6 hooks"; "-[_MTLLibrary newFunctionWithDescriptor:error:] specializes without Apple"), so the
  values are lost on the way: the descriptor's constantValues is a copy -- HakiOS-MTK 157adaa's finding on iOS 27.
- It fits the air19 lines: uber S1 pipelines "writes 0x1, blend on 0x2" against Apple's own S1 pipelines "writes 0x2"
  (with no constant the uber-shader's dest index is 0: the glyph mask goes to the masked-off attachment 0), and the
  uber image pipelines with nothing sampled.
- (Correction of this morning's reading: the "0=50,1=50,8=2,..." at the head of a recipe is the pipeline's SHAPE --
  formats 80 of attachments 0 and 1 and so on -- not its constants; the constants come after " |VERTEX|FRAGMENT|".)
- air21 (tools/air/README.md "air21"): sweet_air_specialize.c from their hooks at 157adaa (vendored as
  tools/air/hk-inject-fc-157adaa.c, MIT: copyWithZone: and setConstantValues: carry the kept values, "!!fc" lines);
  a8ad3e2 + 00e3adb in the plug-in (warm-up by constants too, recipes by whole text, 128 constants); 157adaa/1bbe2d5's
  front-end pieces (pointer phi over a never-taken edge, null-texture zeros, AIR 2.9 read_texture_2d, NaN bias 0,
  unbound constant buffer zeros); air19's texture list with all 16 slots and sizes. Way back: air.args
  "air_noconst=1". Not ported: a135b47 (compile time; one hunk does not apply).
- Checked here: Mesa 25.0.7 clean + patch-mesa.py + patch-air.py mesa: all anchors; air_to_nir.c and air_intrinsics.c
  compile with no warning, air_metal.c and pan_cmdstream.c (v7) with no error (Mesa's native flags). Plug-in step clean;
  recipes.cpp and pipeline.cpp syntax-clean (stub headers); sweet_air_specialize.c compiles (stub ObjC runtime).
  hakiosmetal.m's change read by eye (vertex/fragment are the method's ids).
- Round: upload; air-ios.yml by hand (macos-15-intel), cancel the push twin; drop-metal.yml with the old metal2_run, the
  new air_run, abtest "0 air;replay 45 10", name drop-air21; boot payload-metal21 + drop-air21 with NO air.args;
  after the replay: Control Center ~20 s, widget page ~20 s, home; photos; fetch + log-area after 3-5 minutes. Read:
  "!!fc" lines (values per function), "air21: LABEL: N vertex and M fragment constants", recipes with constants,
  air19 lines of the S1 uber pipelines (writes 0x2 expected) and their texture slots, refusals/crashes, slow pipelines.

### 2026-12-13 11:20 — air21 observed (air_fetch27, pid 209): the constants arrive; the glyphs are still missing
- "!!fc fixed_frag_lph_cph: 58 values, 58 by name, 0 of those not in the function" (74 times), fixed_vert_lph_spc 4;
  "8 hooks". air21 lines: every uber pipeline built with 4 + 58 constants; the blur/path/home shaders 0 (they have none).
- air19: the uber S1 pipelines now "writes 0x2" (TmuaA2S1Xhf_Isrc_Isqr, TimgA2S1Xhf_Ixrg, Tc33A2S1Xhf_Idst...) with
  their image at slot 3 (e.g. 54:656x683), as Apple's own; uber pipelines still "reads 0x7" (the third read is the
  unfolded colour program, a135b47's matter). No refusal, 0 quarantined, no fault; slow pipelines 400-911 ms.
- User: the wallpaper's red tint is gone (the vibrancy now right -- the GL path's "red veil" of 26 November was the same
  effect drawn plainly). Snapshots (7, home and lock screen) right. Control Center photo (11:17): drawn -- airplane,
  AirDrop, camera, NFC, the sun, "Not Playing", the Wi-Fi/BT slashes, the orientation lock's body, the record dot;
  missing -- the Wi-Fi arcs, the BT rune, the lock's shackle and arrow, screen mirroring, the Focus moon, flashlight,
  the volume speaker, the play controls, the record ring: the animated CAPackage glyphs (straight/filled parts drawn,
  curved/stroked parts not). The path_* shaders (QuartzCore's GPU path renderer) are in no pipeline of the boot.
- Next, no build: air.args "rwm_xm_blend=0" again -- the in-shader-blend pipelines of the vibrant glyphs (PBGRAXm_
  TcimBpld/Bvcm/Bdso, TcmaBpld...Lln, TmpcA2S1Xhf_Idst...) are forced to source-over by the pin's rwm_xm_blend_apply;
  tested on 12 December with NO constants (black status band), never with them. HakiOS-MTK's iOS 27 labels "Xmw"
  do not match its "draw.PBGRAXm_" test. air22 (swizzles, 1bbe2d5) committed locally, held until this answers.

### 2026-12-13 11:40 — rwm_xm_blend=0 with constants observed (air_fetch28, pid 55); air22
- User: no change. Snapshots this time include the widget page and Control Center: glyphs as before (straight/filled
  parts only), the battery widgets show the phone outline, the bolt and "100%" but no ring; with rwm_xm_blend=0 the
  Photos widget's backdrop is black (gray with the workaround): the in-shader blends output their source only, so
  rwm_xm_blend stays on (default).
- Census of the Control Center window (11 s, 11214 binds): Tatc (a1 clear) 734, the shape pipelines Tcma...Lln 1173
  (PBGRABsovXm_TcmaA2LlnXhf 382, PBGRABsovXm_TcmaA2S1LlnXhf 321, PBGRAXm_TcmaA2S1LlnXhf 260, PBGRAXm_TcmaA2LlnXhf 210),
  Bvcm 356, TimgBvcm_Isup 254, ...: Apple's own modules, no texture, a float2 + half4 vertex (recipe shape c=1d,
  15=1b). QuartzCore's path_* shaders (GPU path renderer) are in no pipeline. Straight-yes/curved-no fits analytic
  coverage (derivatives, helper lanes) or the shapes' own arithmetic -- not knowable without the shader.
- air22: texture swizzles (HakiOS-MTK 1bbe2d5: dropped by the pin, "CoreAnimation's images whose alpha is swizzled from
  One ... read the X byte as their alpha"), with a line saying whether 16.7 uses them; air.args "air_nirdump=WORDS"
  writes the NIR of the named pipelines with their helper-lane/discard/fetch info (tools/air/README.md "air22").
- Checked here: both patch steps on a clean Mesa 25.0.7, air_metal.c compiles with and without SWEET_IOS (0 errors),
  the worker's changed lines clean (stub headers), sweet_air_specialize.c/recipes.cpp as for air21.
- Round: air-ios (macos-15-intel), drop-metal drop-air22; boot with air.args "rwm_warm=0 air_nirdump=Tcma"; Control
  Center open 30 s, widget page 30 s; photos; fetch + log-area. Read the sweetair-nir-* files (the shape shaders),
  the "air22: texture ... swizzled" lines.

### 2026-12-13 12:10 — air22 observed (air_fetch29, pid 216): the shape pipelines are trivial; air23
- No "air22: texture ... swizzled" line: CoreAnimation 16.7 swizzles nothing (the port stays, harmless).
- air_nirdump=Tcma (rwm_warm=0) wrote six: PBGRABsovXm/PBGRABdotXm/PBGRABaddXm/PBGRAXm _TcmaA2LlnXhf and the two
  S1 ones. Each is fixed_frag_lph_cph specialized to `out = vec4(c.rgb * c.a, c.a)` of the interpolated vertex colour
  (DATA0, or DATA1 for S1), needs_quad_helper_invocations 0, uses_discard 0, uses_fbfetch_output 0; the vertex stage
  fixed_vert_lph_spc: position = UBO2 columns 0,1,2,3 times (x, y, z, w) of a float2 attribute 0, colour = half4
  attribute 3 (driver locations 0 and 1: no hole). So derivatives, the fetch and the shader's arithmetic are out for
  the glyphs: CoreAnimation tessellates the shapes on the processor, and what is missing is in the vertices or the
  draws (counts, indices, streams, matrix, target).
- Checked on the way: culling is off (PIPE_FACE_NONE; -setCullMode: not taken), depth clip GL-style without a depth
  attachment (more permissive than Metal's, cannot lose triangles), no multisample pass, primitive types mapped
  one to one, index ranges walked on the processor.
- air23: air.args "air_drawlog=Tcma" logs those draws with their matrix and first vertices (tools/air/README.md "air23").
  Checked here: both patch steps on a clean Mesa 25.0.7; air_metal.c compiles with and without SWEET_IOS, no warning in
  the new code (-Wall -Wextra).
- Round: air-ios, drop-metal drop-air23; boot with air.args "air_drawlog=Tcma"; right after the replay open Control
  Center for 30 s, then the widget page 30 s; fetch + log-area.

### 2026-12-13 12:20 — air23 observed (air_fetch30): the shapes are LINES; air24 draws them as rectangles
- Boot without abtest (backboardd on air through air.allow since air9), air.args "air_drawlog=Tcma"; 828 air23 lines.
- Every Tcma...Lln draw is **prim 1 = MTLPrimitiveTypeLine**, non-indexed, 14 to 1536 vertices, into 828x1792 and
  offscreen 64x64 / 118x182 / 167x182 / 122x267 targets. Vertices: horizontal one-pixel spans with both ends on pixel
  centres, e.g. (0.5,199.5) -> (1.5,199.5), colour (0.47 0.47 0.50, a 0.0095) half4; matrix 0.00241546 / -0.00111607 /
  translate -1, 1 (the target's pixels, 1:1); streams inside their buffers. So the geometry is right and LINES are
  what the Mali does not draw: this library's rasterizer had no line_width (0 into panfrost's primitive size), and on
  the GL path the same spans at width 1 did not show either until fix38 drew them as triangles (2026-11-30: the battery
  ring and the charging glyph came back). Same cause as November's ring, met again on the Metal path.
- air24 (tools/air/README.md "air24"): the lines of a fixed_vert_lph_spc pipeline as the rectangles they cover, rebuilt
  on the processor and uploaded (fix38's construction); line_width 1. air.args "air_linequads=0" off.
- Checked here: both patch steps on a clean Mesa 25.0.7; air_metal.c compiles with and without SWEET_IOS, no warning in
  the new code (-Wall -Wextra); the construction checked by hand on the logged span: rectangle x 0.5..1.5, y 199..200,
  one pixel by the top-left rule, as fix38's span 312.5..349.5 -> one row.
- Round: air-ios, drop-metal drop-air24 (abtest empty), no air.args; Control Center and the widget page; photos +
  fetch + log-area. Expected: the glyphs' curved/stroked parts and the battery ring back; cost to watch (vertices
  rebuilt per draw: fix39's masks if it shows).

### 2026-12-15 — air24 observed (air_fetch32, log-area32); air25 written (not built)
- air24: "lines drawn as triangles" lines present; the battery widgets' rings are back (snapshots). MALI summary lines:
  0 faults, 0 resets. No snapshot shows Control Center: its glyphs are NOT verified. A thin line under the battery
  icon on the lock screen snapshots: to check on the panel.
- air25: HakiOS-MTK a135b47 rebased on our patched tree (7 hunks as they are, the load's call site placed by hand).
  Checked: applies to the simulated tree. NOT compiled (no Mesa tree in the sandbox): the CI build is the first.

### 2026-12-15 — air24 and air25 observed; air26 written (not built)
- air24: user confirms Control Center's icons show; battery rings back. The missing-glyphs problem is closed.
- air25 (air_fetch33, log-area33, pid 210): 1 slow pipeline line (230 ms; the same one 628 ms before), 21 in the
  previous boot (pid 55, up to 1168 ms). Frames over 20 ms: 17.2 % vs 16.7 % on a stretch of similar length: no change.
  0 GPU faults, 0 resets. One boot only; cached pipelines may account for part.
- air26: air_passtime=1, GPU time by kind of pass, to choose what to fix for the slow frames.

### 2026-12-15 — air26 observed (air_fetch34 passtime on, air_fetch35 off); 0188 written (not built)
- air_fetch34 (air_passtime=1, 97 windows): the 720x1604 shadow pass (our 828x1792 -> panel scale, 1 draw) 53 % of the
  timed pass time, 1.83 ms a pass flush-to-fence; the 828x1792 PBGRAXm_A2Xhf composite 39 % (~16 draws, 1.35 ms); all
  others < 3 % each. Floor of a timed pass (64x64) 0.35 ms. Passtime serialises the GPU: its own GPU-busy figures and
  its slow-frame split (encoding inflated) are not usable.
- air_fetch35 (new boot, passtime off; sweetair.log lines 5398- of the fetch's section, log-area35's 219 new "256
  chains" windows): GPU busy median 82 %, p90 98 %, longest chain 8-10 ms; 0 faults, 0 resets. Frames over 20 ms
  15.8 % (391/2469): GPU 157, commit late 149, our encoding 83. rwm perf while moving: 23-27 cb/s, ~75 draws/cb,
  cpu 5-6 ms/cb. The GPU is the limit while moving: the shadow pass is the first thing to take off it.
- Open Mapple (open-mapple.pages.dev, realme 8i MT6781 Mali-G57; xnu_kernel_mediatek_common MappleFramebuffer.cpp +
  MappleLetterbox.h, MIT): direct scanout and "mp_fb_rsz" -- MMSYS routes OVL0 -> RSZ0 -> RDMA0 and RSZ0 scales the
  frame onto the panel (MT6781: RSZ0 0x14008000, OVL0_MOUT_EN 0xf18, RSZ0_MOUT_EN 0xf1c, RSZ0_SEL_IN 0xf24,
  RDMA0_SEL_IN 0xf28, mutex MOD bit 3 = RSZ0, RSZ regs ENABLE 0x0 / CON_1 0x4 / IN_IMAGE 0x10 / OUT_IMAGE 0x14 /
  STEP_H 0x18 / STEP_V 0x1c / H_INT..V_SUB 0x20-0x2c / SHADOW_CTRL 0xf0, step in 1/32768 px). Mode 1 = read only first.
  Their Metal driver was tried here on 2026-11-23 and parked (G52 faults); only the display part is new.
- MT6768 (lamu live.dts): the display blocks at MT6765's addresses (OVL0 0x1400b000, OVL0_2L 0x1400c000, RDMA0
  0x1400d000, RSZ0 0x14015000, mutex 0x14016000, MMSYS 0x14000000, larb0 0x14003000); framebuffer reservation
  0x78200000 + 16 MB (two 828x1792 frames fit). Plan without new M4U mappings: copy the frame unscaled into the
  reservation, OVL0 L0 828x1792 -> RSZ0 -> 720x1604 -> RDMA0; the driver stops drawing shadows.
- **0188** (SweetFramebuffer.cpp, read only): "SWEET DISP (0188)" lines at start, every non-zero word of MMSYS_CONFIG,
  mutex 0x000-0x3ff, OVL0 0x000-0x5f, RDMA0 0x000-0xff, larb0 0x380-0x3ff, RSZ0 0x000-0xff only if MMSYS_CG_CON0
  bit 9 is clear (MT6765's RSZ0 gate; a gated block may stall the bus). Boot-arg sweetdispdump=0 off, 2 forces RSZ0.
  Checked: applies after 0001-0187 (SweetFramebuffer.cpp rebuilt from its 29 patches); the new code syntax-checked
  with stub headers. NOT built.
- Round: upload 0188; xnu.yml by hand (macos-15-intel), cancel the push twin; payload-metal22 = repayload
  payload-metal21 + kernel `--expect "SWEET DISP (0188)"`; boot it with drop-air26 and an empty air.args. Read the
  log-area: the "SWEET DISP (0188)" lines. Way back: payload-metal21.

### 2026-12-15 23:30 — 0188 observed (payload-metal22, log-area36): RSZ0 cannot take 828-wide frames
- 34 "SWEET DISP (0188)" lines, 0 faults / 0 resets. MMSYS_CG_CON0 0x2f040a7f: OVL0, OVL0_2L, RDMA0 clocked; RSZ0
  (bit 9), WDMA0 (bit 11) and the MDP blocks (bits 0-6) gated. Mutex at 0x14016000 reads all zero (the display mutex
  is elsewhere, probably 0x14001000). larb0 +0x380: port 0 = 0x2 (bit 0 clear: OVL0 reads physical addresses, no
  M4U -- why 0x78200000 shows), ports 1-7 = 3/3/3/0xb/9/9/9 (bit 0 set: through the M4U).
- Motorola's own source for this phone (github.com/MotorolaMobilityLLC/kernel-kernel_device_modules-6.6, branch
  android-15-release-vvta35, mediatek_v2/mtk_drm_ddp.c "MT6768_*" and mtk_disp_rsz.c) names the routing: OVL0_MOUT_EN
  0xf3c (b0 PATH0, b1 OVL0_2L, b2 WDMA0, b3 RSZ0), OVL0_2L_MOUT_EN 0xf40 (b0 PATH0, b1 WDMA0, b2 RSZ0), RSZ0_MOUT_EN
  0xf44 (b0 PATH0, b1 OVL0, b2 OVL0_2L, b3 RDMA0_RSZ0_SEL, b4 WDMA0), RDMA0_RSZ0_IN_SOUT_SEL 0xf48, RDMA0_SOUT_SEL
  0xf4c, DITHER0_MOUT_EN 0xf50, PATH0_SEL_IN 0xf54 (0 OVL0, 1 OVL0_2L, 2 RSZ0), RSZ0_SEL_IN 0xf58 (0 OVL0, 1 OVL0_2L,
  2 RDMA0), RDMA0_RSZ0_SEL_IN 0xf60, COLOR0_OUT_SEL_IN 0xf64, DSI0_SEL_IN 0xf68, WDMA0_SEL_IN 0xf6c; mutex MOD0 0x30,
  SOF 0x2c, bits OVL0 7, OVL0_2L 8, RDMA0 9, ..., DSI0 16, RSZ0 17. Read now: OVL0 -> OVL0_2L -> RDMA0 -> COLOR0 ->
  ... -> DITHER0 -> DSI0 (0xf3c=2, 0xf40=1, 0xf54=1, 0xf4c=1, 0xf50=1, 0xf68=1).
- **Blocker**: mt6768_rsz_driver_data has tile_length 736 -- MediaTek's driver refuses to scale a frame wider than 736
  pixels ("need rsz but input width > limit"). Our frames are 828 wide: OVL0 -> RSZ0 -> RDMA0 (Open Mapple's way on
  MT6781, limit 1200) does not fit this chip. 0189 as planned is dropped.
- Ways left for the 720x1604 shadow pass: (a) native 720x1604 (no shadow pass, -22 % pixels in every pass; needs
  UIKit's status bar at 360x802 pt; HakiOS components/statusbar picks providers by screen width); (b) the MDP
  (memory to memory: MDP_RDMA0 -> MDP_RSZ0 -> MDP_WROT0 into the panel memory; its larb ports go through the M4U and it
  tiles; Open Mapple's MTKMDP.cpp on MT6781); (c) keep the GPU scale. OVL0 reading physical memory allows direct
  scanout of panel-sized frames below 4 GB later (no CPU copy).

### 2026-12-15 23:40 — native 720x1604, step 1: a measuring boot (payload-metal22-720)
- User's choice (decision card): native 720x1604 instead of the GPU shadow pass. HakiOS's components/statusbar
  (inject_statusbar.c) only shifts the leading region past a hole-punch camera (leadingCenteringOffset): it does not
  give UIKit a provider for a new width, so the red rdar:45025538 bar at 360x802 pt @2 is still ours to solve.
- Step 1, no code: **payload-metal22-720.bin** = payload-metal22 with boot-args sweetfb_w=720 sweetfb_h=1604
  sweetfb_ppi=326 and ADT /arm-io/disp0 canvas 720x1604 (subtype 1792, display-scale 2 kept), made with the new
  **tools/payload-set.py** (boot-args and 4-byte ADT values changed in place, same kernel; 246 bytes differ, header
  and kernel identical; boot line 596 bytes). SweetFramebuffer: panel = presented -> one to one, no shadows (0180);
  SweetMTLDriver air: scale only when panel != presented (no shadow pass). Boot with drop-air26, empty air.args.
- Read: GPU busy ("256 chains" windows) and air10 slow frames against air_fetch35 (82 % median, 15.8 %), the pace
  line, snapshots (status bar red expected; wallpaper, layout at 360 pt), crashes. If the gain is small: stop there.
  If it is real: step 2, a dylib that picks a status bar visual provider for 360 pt in SpringBoard and the apps.

### 2026-12-15 23:45 — payload-metal22-720 observed (air_fetch37, log-area37, video): native 720 works, CPU-bound now
- "SWEET FB: AppleCLCD 720x1604 ... presented as 720x1604 (unscaled, 326 ppi)"; passes 720x1604 only, no shadow pass.
- Video stills (user, 23:34): home, App Library, widget page (battery 100 %), iOS 16 wallpaper all drawn and laid out
  at 360 pt; status bar red rdar:45025538 as expected. No new crash reports (sweetcrash files identical to fetch35's).
- Against air_fetch35 (828, passtime off): GPU busy median 82 % -> 71 % (p90 98 -> 87), longest chain 8 -> 7 ms;
  GPU time per frame shown ~15.6 -> ~14.0 ms (all clients, different use: rough); frames over 20 ms 15.8 % -> 11.5 %;
  causes late commit 149 -> 180, our encoding 83 -> 82, **the GPU 157 -> 24**. 0 faults, 0 resets.
- Pace while moving unchanged: 24-28 cb/s, "between" ~31-35 ms/cb, cpu 4.4-5 ms/cb. The GPU is no longer the limit;
  CoreAnimation's late commits (CPU) are. 720 keeps GPU headroom for when the CPU side improves.

### 2026-12-15 23:55 — native 720, step 2a: sweetsbar (how UIKit picks the status bar, observe only)
- User's choice (decision card): keep native 720x1604 and fix the status bar. First a library that only looks, so
  the provider is chosen from what UIKit really does and not from guesses.
- **tools/sweetsbar/sweetsbar.c** -> /usr/local/lib/sweetsbar.dylib, built by the new **sbar.yml** (macos-15,
  Xcode 16, ad-hoc signed), whose artifact is the drop (drop-sbar1: the dylib alone; root.cmd and the rest stay on the
  phone). Loaded into SpringBoard only, by the kernel: boot-arg
  `sweetenv=SpringBoard:DYLD_INSERT_LIBRARIES=/usr/local/lib/sweetsbar.dylib` (0162; dyld takes it in a platform
  binary since 0153; launchd would strip it). In any other program it does nothing.
- It writes /var/tmp/sweetsbar.log (outbox): every *StatusBarVisualProvider* class in UIKitCore, SpringBoard and the
  *Status*/*SpringBoard* frameworks (superclass, own class methods with types, own instance methods); the first 6
  calls of each of those class methods and of each *isualProvider* method of a *StatusBar* class (and UIApplication,
  UIScreen, UIWindowScene, SpringBoard) with arguments and result, nested calls indented; calls per method at 20/60/
  180 s; UIScreen bounds/nativeBounds/scale/nativeScale/_referenceBounds/... at 20 and 60 s; MobileGestalt
  ArtworkDeviceSubType, ArtworkTraits, main-screen-* at 20 s. Only methods taking and giving pointers/integers are
  wrapped (one block per method, so super calls reach the superclass's original); doubles/structs are listed only.
- Off unless asked: /var/sweet/sbar.args with `force=CLASS` (a *StatusBarVisualProvider* class) makes every wrapped
  *isualProvider* method that gives a Class give CLASS (logged): the next step can be a text file, not a build.
- Checked here: syntax with stub Apple headers; logic in a Linux harness (GNUstep libobjc2, fake UIKit classes named
  as UIKit's, ASan + UBSan clean): super chain, 6-call cap, counts, force, bad args file. NOT built for iOS yet.
- **payload-metal22-720sb.bin** = payload-metal22-720 (same kernel, same ADT) with payload-set.py: sweettouchdelay,
  sweetkeydelay, sweetconndelay (30 = their default since 0104/0107/0110) and sweetlog (1 = default, 0047) removed,
  sweetenv added; boot line 605 bytes (limit 607). sha256 ff6fd12d...; only the boot line differs.
- Round: upload (sbar runs by itself on the push, or by hand; drop-sbar1), pack drop-sbar1 from a NEW folder, boot
  payload-metal22-720sb.
  Read: log-area "SWEET ENV: SpringBoard += DYLD_INSERT_LIBRARIES=..." and the sweetsbar.log section of the fetch.
  Way back if SpringBoard loops: boot payload-metal22-720.bin (no sweetenv: the dylib is never loaded).

### 2026-12-16 00:20 — drop-sbar1 observed (air_fetch38, log-area38): the library came after SpringBoard
- sbar built (drop-sbar1: sweetsbar.dylib 89072 bytes, arm64, minos 16.0, ad-hoc signed). sweetboot.log: "installed
  /usr/local/lib/sweetsbar.dylib", generation 1797376210311, applied 23:10:40 UTC.
- log-area38: "SWEET ENV: SpringBoard += DYLD_INSERT_LIBRARIES=/usr/local/lib/sweetsbar.dylib" once, then "exec
  SpringBoard" (pid 26, never restarted) and only ~90 lines later "exec sweet-boot": SpringBoard starts before sweet-boot
  installs a drop. No sweetsbar.log, no new SpringBoard crash: dyld skipped the missing inserted library silently (the
  AMFI dyld policy 0xff of 0153 includes "allow failed library insertion").
- Rule: a new file read by SpringBoard at launch (a library, /var/sweet/sbar.args) acts from the next boot, or in the
  same boot only with a root.cmd "restart SpringBoard FILE" line (as drop-metal's abtest does; root.cmd is replaced
  whole by a drop, so keep its other lines). Round: boot payload-metal22-720sb again, no new drop.

### 2026-12-16 00:45 — sweetsbar v1 loaded (air_fetch39, log-area39): SpringBoard crash loop caused by v1; v2
- Second boot with payload-metal22-720sb, no new drop: the library loaded this time (33 "===== sweetsbar:" headers in
  the 1 MB tail of the log, 36 SpringBoard crashes) and SpringBoard never came up: black screen with the small white
  progress bar (user).
- Every run: class listing at 0.15 s; at ~0.97 s +[_UIStatusBarVisualProvider_iOS
  visualProviderSubclassForScreen:visualProviderInfo:] (screen bounds 360x802, mode 720x1604, info nil) asks Phone,
  Phone asks Split, all give Nil; then +[_UIStatusBarVisualProvider_Fallback scalesWithScreenNativeScale]: the Fallback
  (the red rdar:45025538 bar) is what UIKit takes. At ~3.5 s -[_UIStatusBar _prepareVisualProviderIfNeeded] ->
  visualProviderInfo nil -> +[Fallback requiresIterativeOverflowLayout] 0, then the crash.
- Crash: SIGSEGV, fault address just below sp in the main thread's stack guard (stack overflow), same pc and lr
  every time. Cause: v1 sent -description to collection arguments; the next wrapped call is
  +[_UIStatusBarDisplayItemState setupRelationsBetweenDisplayItemStates:visualProvider:], whose dictionary of display
  item states describes itself without end. The library's fault, not UIKit's.
- Provider classes (UIKitCore, iOS 16.7): FixedSplit : Split : Phone : iOS; Split828, Split1080_Wide, Split1125,
  Split1170(_Wide), Split1242, Split1284(_Wide) : FixedSplit; Split1080 : Split1125; DynamicSplit : Split; LegacyPhone
  : Phone; Fallback : NSObject. Class constants (double, CGSize): nativeDisplayWidth, notchSize, height, baseFontSize,
  leadingCenteringOffset, pillCenteringOffset, trailingEdgeInsetLeadingAdjustment, additionalBottomLeadingMargin, ...;
  FixedSplit instance geometry: referenceWidth, notchRect, leading/trailing/pillCenteringEdgeInset,
  leading/trailingEdgeInsets.
- **sweetsbar v2** (tools/sweetsbar/sweetsbar.c, log header "===== sweetsbar v2: "):
  - no -description except to NSNumber, NSValue, NSNull and UIScreen; strings by UTF8String; collections by class,
    count and the first 8 keys or items (in that leaf form);
  - call logging moved out of the wrapper (noinline): a call that is not logged costs little stack;
  - force=CLASS as in v1 (a bad force line no longer cancels a good one); new set=CLASS.SELECTOR=VALUE for methods
    without arguments of *StatusBar* classes (double, BOOL, integer, CGSize/CGPoint as "W,H"; an own method is
    replaced, an inherited one is added to the class only);
  - also wraps the providers' init and setupInContainerView:; remembers (weakly, objc_storeWeakOrNil, up to 4) the
    providers -[_UIStatusBar visualProvider] gives, and at 20 and 60 s logs their class constants, their geometry,
    their status bar's frame, and the set= values with the ones they replaced;
  - safe mode: 3 SpringBoards in a row dead within 60 s with the same sbar.args (FNV-1a hash) -> nothing forced or
    set until sbar.args changes (/var/tmp/sweetsbar.state, in the outbox);
  - empties v1's log once and lists the classes only in that first run.
  - Checked here: Linux harness (libobjc2; fake Foundation collections whose -description aborts or recurses; fake
    UIKit chain iOS -> Phone -> Split -> Nil -> Fallback, FixedSplit and Split828 constants): force, set= on own,
    inherited, instance, BOOL and CGSize methods, bad lines, safe mode after 3 early deaths and its end when the args
    change, other programs untouched; ASan + UBSan clean. Built for iOS only by CI.
- sbar.yml: drop drop-sbar2 = the dylib + var/sweet/sbar.args "force=_UIStatusBarVisualProvider_Split828" (input
  args: lines separated by ";", "-" for no sbar.args, "# off" to stop forcing).
- Why Split828: same @2 scale, ADT subtype 1792 (XR); a notch layout leaves the centre free for the punch-hole camera
  (LegacyPhone would put the clock under it). If the layout is wrong at 360 pt: set= on Split828 (nativeDisplayWidth,
  notchSize, leadingCenteringOffset, ...) in a new sbar.args, no build.
- Round: upload, drop-sbar2 (from the push run), pack it from a NEW folder, boot payload-metal22-720sb. The first
  SpringBoards of that boot still load v1 and crash until sweet-boot installs v2; the next one loads v2 with the force.
  Way back: payload-metal22-720.bin (no sweetenv).

### 2026-12-16 01:05 — drop-sbar2 observed (air_fetch40, log-area40): status bar fixed
- One v1 SpringBoard crashed (2 "exec SpringBoard" in log-area40), then sweet-boot installed v2 + sbar.args and the
  next SpringBoard (pid 250) loaded v2: "force: +[_UIStatusBarVisualProvider_Split
  visualProviderSubclassForScreen:visualProviderInfo:] gave Nil, gives _UIStatusBarVisualProvider_Split828". Alive
  over 95 s, no SAFE MODE, state back to 0 at 60 s. Every status bar SpringBoard made used Split828.
- Main bar: _UIStatusBar 360x48 in UIStatusBarWindow. Split828 constants: height 48, nativeDisplayWidth 828, notchSize
  227x32, leadingCenteringOffset -1.5; the instance scales them to the screen: referenceWidth 360, nativeDisplayWidth
  720, notchSize 178.3x25.6, centering insets 39/40/41. Screen: _peripheryInsets 32 0 32 0, _displayCornerRadius 33.33,
  _artworkSubtype 0, _screenType -1. MobileGestalt: ArtworkDeviceSubType nil, ArtworkTraits.ArtworkDeviceSubType 1792,
  main-screen 828x1792 (stale), ProductType iPhone10,3.
- The 8 air snapshots of the fetch (180x401) show the clock on the left and the battery on the right, no red bar.
  User: the apps' bars are normal too (SpringBoard draws them). No set= needed.
- MobileGestalt alone cannot do it: UIKit wants subtype AND resolution of a real iPhone (DynamicCow's "red bar fix"
  also changes the resolution); 720x1604 is none. Keep the forcing library.
- About says "iPhone X": intended (identity iPhone10,3 since 0059; the image is the iPhone X's 16.7.16, A11 plain
  arm64; an A12+ identity would want arm64e).

### 2026-12-16 01:45 — fetch40 read for the CPU side; air28 written (not built): GEM_CLOSE off the drawing thread
- Correction: the "~26 fps when moving" of the last rounds was rwm perf cb/s over 10 s windows that hold the replay's
  rests (26 fps was the metal2 era). The moving rate is the "air2: pace ... moving N fps" line (sweetmtl2.log):
  fetch35-40 in the replay 54-59 fps, fetch40 by hand 47.6-49.3. sweetair.log and sweetmtl2.log hold several boots:
  split them by "done at" (kernel clock).
- fetch40 (720 native): 3049 frames, 340 late (11.2%): commit late 212, our encoding 81, GPU 39, the rest 8. Replay
  windows 6-10% late, the two by hand 16-17%. CPU per frame ~12.5 ms on CPU 6 (display thread ~7 + sweet-air-display
  ~5, both bound to the A75 by 0170; PRF and waitprof agree): ~60% ours (libsweet-air = Gallium panfrost + sweet-drm),
  ~35% QuartzCore. Late frames: 11-16 passes, 90-112 draws, encoding 5-7 ms, GPU 9-13 ms.
- sweetdrm-time.log: "render 0x9" (GEM_CLOSE on the display thread) 1-7 per 10 s in the replay, 53 by hand (84 ms,
  longest 13.9 ms), 10-14 ms each: SweetMaliUserClient::freeBuffer (0135, still so in 0185) waits for the fences of the
  chains that named the buffer (fLast when a chain named none) before it unmaps, so the frame waits for the frame
  before it on the GPU. "others 0x9" 43-98 per 10 s. CREATE_BO on the render thread 31-75 per 10 s (by hand 126-177),
  0.7 ms mean, longest 3-14 ms. The sampler (sweet-waitprof) suspends the display thread every 8 ms of running.
- air28 (tools/panvk-ios/sweet-drm/sweet.drm.c): GEM_CLOSE's kernel call goes to a thread of its own
  ("sweet-drm-close", QoS default), in order, as Linux's GEM_CLOSE never waits. This process's side (map_forget,
  host_forget, the 'X' history line) stays on the caller's thread and drmIoctl returns at once. Until the call the
  handle is still the kernel's, so no CREATE_BO or IMPORT_HOST can get its number (both take a free slot). Queue of 256
  (the kernel has 4096 handles); full, or no thread: the caller closes, as before. Off (every close on the caller's
  thread): /var/sweet/drm-syncclose, SWEET_DRM_SYNCCLOSE=1, or the abtest token "syncclose".
  sweetdrm-time.log: "air28: GEM_CLOSE on the closer's thread N (kernel N us, longest N us, at most N queued), on the
  caller's N (since the start)"; the closer's calls count under "others 0x9"; a GEM_CLOSE of 1 ms or more on the render
  thread now gives a "wait stack" line too. sweetdrm.log: "sweetdrm: air28: GEM_CLOSE on a thread of its own" or "on the
  caller's thread (syncclose)".
- Checked here: syntax-clean on the stub headers, no new warning (Mesa's -Werror set, -Wshadow, -Wformat=2). Linked
  against a fake SweetMali (GEM_CLOSE 10 ms): the drawing thread's close 10 us mean (worst ~150 us) instead of 10.2 ms,
  every handle closed once, in order, on sweet-drm-close; the switches (SWEET_DRM_SYNCCLOSE=1/0, phases
  "2-air+syncclose", "3-syncclose", "1-syncclose+noprof" taken; "2-air+nosyncclose", "1-air+synccloseX" not); a full
  queue falls back to the caller; 4 threads x 3000 create/close with lowest-free handle reuse: no double close, nothing
  left open; ThreadSanitizer: nothing in the new code (one old benign race, bo_cache_on's lazy start).
- Round: upload; air-ios.yml by hand (macos-15-intel); the panvk-ios push run (the shim's path) can be cancelled;
  drop-metal.yml with the old metal2_run, the new air_run, name drop-air28, abtest
  "140 air+syncclose;140 air;140 air+syncclose;0 air;replay 45 10"; boot payload-metal22-720sb.bin + drop-air28, do not
  touch for ~10 minutes (four phases, A B A B), then ~1 minute by hand (App Library, open and close two apps); fetch +
  log-area.
- Read, per phase (its backboardd pid): render 0x9 (about 0 in the "air" phases), others 0x9 and the air28 line,
  render 0x42; air10 late frames and their causes; "air2: pace" moving fps; the display thread's run time per frame.

### 2026-12-16 10:00 — air_fetch41/42: drop-air28 carried the old library (two A/A runs); a GPU fault
- drop-air28's libsweet-air.dylib was drop-air26's (md5 691492fa4b90, 15248032 bytes, no "sweet-drm-close" in it): the
  drop was made with the earlier air run, minutes before air-ios had built air28. air_fetch42 booted the same zip
  again ("drop-air28 (1).zip", byte for byte drop-air28.zip). Before booting a drop:
  `unzip -p drop-X.zip usr/local/lib/libsweet-air.dylib | grep -a -c sweet-drm-close` (0 = the old library).
- So both are A/A runs (four phases, one library): fetch41 7.3-7.9 % of frames late, 56.6-57.8 fps moving; fetch42
  7.4-9.3 %, 57.4-57.8 fps, no GPU reset. The noise between phases: ~2 points of late frames, under 1 fps.
- fetch41 phase 2 (pid 301, kernel 3117.67 s): GPU reset after "AS0 fault status 0x2e002c3 at 0x657c4000" =
  translation fault, level 3, READ, at exactly the end of handle 629 (GPU 0x657a0000-0x657c4000, 0x24000 bytes, NOEXEC,
  made at 3064.9 s). The chain: the fragment job of a 720x973 pass (draws PBGRAXm_TatcA2S1Xhf,
  PBGRABsovXm_TimgA2S1Xhf_IalpCcl, PBGRAXm_Tc4pA2Xhf_IsrcM1); hang file sweetair-hang-2204145B-301-0.txt ("a command
  buffer took 4031 ms"). Old code (not air28): a read one past a buffer's end, not looked into yet.
- fetch42 by hand: first-use pipeline compiles ("slow pipeline draw.PBGRAXm_TimgBdsoA2Xhfn_Isrc: 241 ms", "40
  pipelines in 1324 ms"); "pixel format 30 ... LA08 162x126 not importable"; "surface 278 has 2784 bytes a row, not a
  multiple of 64" (copied back).

### 2026-12-16 11:40 — air28 observed (air_fetch43); the app-transition glitches explained; 0189 written (not built)
- drop-air28b carried air28 (libsweet-air.dylib 15264864 bytes). Phases: 1 pid 55 "air+syncclose" (A), 2 pid 292 "air"
  (B), 3 pid 333 "air+syncclose" (10-20 s before the fetch), no phase 4.
- In the replay: A 8.0 % late (commit late 121, our encoding 16, GPU 0, other 3), 57.8 fps moving; B 8.1 % (117, 32,
  3, 0), 57.5 fps: inside the A/A noise above.
- sweetdrm-time.log: render 0x9 A 63 calls / 479 ms (longest 62.1 ms), B none; others 0x9 A 698 / 920 ms, B 540 / 916
  ms (longest 118.4 ms, on the closer); render 0x42 A 554 / 374 ms (longest 14.0), B 465 / 288 ms (7.3). B's line:
  "air28: GEM_CLOSE on the closer's thread 543 (kernel 916633 us, longest 118422 us, at most 8 queued), on the
  caller's 0". No closer error, no GPU reset. air28 does what it should (no GEM_CLOSE left on the drawing thread; a
  62 ms stall gone in A's 133 s), but the replay's late frames are late commits, not closes: no measurable change.
  Kept on (by hand closes were ~50 per 10 s in fetch40).
- User: moving between apps "glitcha tutto un po come nel video". Not normal. The fetch37 video frame by frame (11.3-
  12.0 s, App Library, Settings opened and closed): dark rectangles in the wrong places, pieces of earlier frames, the
  sharp wallpaper flashing behind the blur with a vertical seam, the status bar gone in many frames. (On 15/12 a few
  stills looked fine: too few.)
- Cause, from the kernel log (la37, la41, la43): at 720 the default surface (the panel memory, surface 1, 720x1604,
  bpr 2880) is the presented size, and CoreAnimation takes it as one of its two swap buffers: "SWEET FB: swap N layer 0
  surface 1 ... bpr 2880" every other swap, CoreAnimation's own surface 2 (bpr 3072) in between; at 828 the swaps named
  2 and 3. present() skips surface 1, so every other frame the GPU drew straight into the memory being scanned out
  (tile by tile, without 0169's timing) while the presenter copied surface 2 over the same memory, and CoreAnimation's
  partial redraws into surface 1 started from surface 2's picture instead of its own. The presenter's "copy N us
  average" (1.5-1.8 ms) is over frames half of which were not copied (~3 ms each).
- **0189** (xnu/patches/0189-mt6768-fb-own-default-surface.patch): presented one to one, the default surface is memory
  of its own (sweet_surface_create_buffer: as a client's create, rows of 3072 bytes, wired count), starting with the
  panel's picture, copied by the presenter like CoreAnimation's own; scaled or cropped, unchanged. Boot-arg
  sweetfb_ownsurface=0: as before. Also: a frame whose GPU work is not done 100 ms after its swap, with no newer frame,
  is waited for up to 3 more times (sweetfb_waitdrawn, 0-50; 0 = as before) instead of being shown half drawn, where it
  stayed until the next swap. Lines "(0189)": the default surface at start, the presenter's setting, and every 10 s
  (when not zero) the waits and the frames shown half drawn after all.
- Checked here: applies after 0001-0188 (git apply, patch -p1); SweetSurface.cpp and SweetFramebuffer.cpp, before and
  after, compile with no error and no warning (-Wall -Wextra -Wformat) for arm64-apple-darwin on stub headers (syntax
  and types only; the real headers are on the runner).
- Round: upload; xnu.yml by hand (runner macos-15-intel), cancel the push run; the xnu-kernel artifact into a new
  folder; `repayload.py payload-metal22-720sb.bin K/kernel.development.sweet payload-metal23-720sb.bin --expect
  "(0189)"`. Drop **drop-air29**, made by hand from drop-air28b (same files, air28): abtest "0 air" + "replay 45 10"
  (one phase, so no restarts while used by hand), root.cmd's restart keyed to /var/sweet/abtest.drop-air29. Boot, do
  not touch for ~4 minutes (the drop's restart, then the replay), then by hand: App Library, open and close Settings
  and two apps, filmed; fetch + log-area.
- Read: "SWEET FB: default surface N ... (0189)"; the swaps naming 2 and N; the presenter's copy average (~3 ms
  expected), frames shown against swaps, replaced by a newer one, scan wait; the 0189 waits line; the replay's late
  frames and moving fps against fetch43 (8.0-8.1 %, 57.5-57.8 fps); the video.

### 2026-12-16 22:50 — 0189 observed (air_fetch44, payload-metal23-720sb + drop-air29): glitches gone; air30 written
- "SWEET FB: default surface 2, 720x1604, 3072 bytes a row: memory of its own ... (0189)"; backboardd's own surface is
  3, and the swaps name 3 and 2 in turn (no swap names the panel memory any more). Presenter: copy 3.3-3.7 ms average
  (longest 5.7 ms, CPU 7: every frame copied now, half of them were skipped before), frames shown about equal to swaps,
  0 replaced, no "(0189)" wait line (no frame shown half drawn). 0 GPU faults or resets, no new crash report.
- Replay (pid 211): 2125 frames, 8.1 % late (commit late 124, our encoding 38, GPU 4, other 6), moving 55.6-58.9 fps:
  as air_fetch43. User (22:44): the glitches between apps are gone, "ma lagga".
- The log area is a ring: this boot is its first ~4470 lines, then older boots (pid 292 = air_fetch43). The fetch has
  only ~4 s by hand (7 touches): "9 pipelines in 249 ms", frames 75-94 ms apart with encoding 11-18 ms; after the
  start "36 pipelines in 1253 ms" (worst buffer 80 ms) and "15 pipelines in 303 ms" (worst 247.5 ms).
- So the lag by hand is first-use pipeline builds on the drawing thread: the warm-up still had air_fetch1's 83
  recipes. air30 (tools/air/README.md): `tools/air/merge-recipes.py` adds every whole recipe said in air_fetch34-44,
  202 in all (each piece checked at 150 characters, every line parsed with the driver's recipe_parse); data only.
- Round: drop-air30 made by hand from drop-air29 (only usr/local/share/sweet/air/rwm-recipes.txt and root.cmd's
  abtest.drop-air30 differ), same payload-metal23-720sb.bin. The tools/air upload starts air-ios by push: not needed
  for this test (the drop carries the file). Read: the warm-up line (built, ms), "!rwr ... used", rwm perf's
  "pipelines in N ms" in the first minute and by hand, air10's encoding-late frames by hand.

### 2026-12-16 23:30 — air30 observed (air_fetch45, payload-metal23-720sb + drop-air30): the lag gone; 0190 written
- Warm-up: "202 of 202 pipelines built in 14320 ms" (197 made: 10.8 s translating, 2.6 s compiling), on its own
  thread from the start; the first minute's worst buffer 238.6 ms while it ran. By hand: one pipeline built on the
  drawing thread (113 ms) where air_fetch44 had 8 (249 ms), later windows "4-5 pipelines in 4-6 ms". The user (23:14):
  the lag is gone, "ogni tanto qualche glitch si vede". Replay windows 7-9 % late frames (mostly commit late), as
  air_fetch44. Presenter: copy ~3.5 ms, scan wait ~10-11 ms, no "(0189)" wait line, 0 GPU faults or resets.
- fetch45 said 2 recipes not in the file (`merge-recipes.py air+fetch45.txt`: 202 -> 204, both parsed by
  recipe_parse): rwm-recipes.txt updated, data only.
- The glitches left: every 10 s 4-9 more swaps than frames shown, with "0 replaced" -- swaps overwritten in fPending
  before the presenter took them: CoreAnimation runs two frames ahead. It has two surfaces (3 and 2) and nothing tells
  it when the display is done with one (SwapWait returns at once, no swap-complete notification), while the presenter
  copies a frame 10-14 ms after its GPU work (the frame done wait, then the copy). The frame after next, into the same
  surface, can be drawn meanwhile: a mix of two frames on the panel.
- Patch 0190 (xnu/patches/0190-mt6768-fb-stage-and-reuse-check.patch, after 0189): the frame copied out of its
  surface right after the GPU wait, into the panel from there after the frame done; the last 8 swaps kept, and a frame
  whose surface may be drawn into again (a later swap naming it with the chains before it done, or the last later swap
  drawn) not shown / its copy thrown away, the newest whole frame instead; SwapWait counted and its first 8 calls
  logged. Boot-args sweetfb_stage=0 (as 0189), sweetfb_reuse=0 (copy out, no check). Checked: applies after 0189,
  syntax-checked against stub headers (no new warnings).
- Round: xnu.yml by hand, kernel into payload-metal24-720sb.bin (`repayload.py payload-metal23-720sb.bin
  k0190/kernel.development.sweet payload-metal24-720sb.bin --expect "(0190)"`), drop-air31 (= drop-air30 with the
  204 recipes, root.cmd abtest.drop-air31). Read: the 0190 start line; "SwapWait N: in ..." (what CoreAnimation waits
  for); the 10 s "(0190)" line -- copies out (~3.5 ms), thrown away, not shown, from the history, never shown; the
  copy into the panel (expected ~1-2 ms); late frames and fps against fetch45; glitches by hand.

### 2026-12-16 23:55 — air_fetch45 swept for what is left in GPU, CPU and graphics; 0191 written; lskdd off
What fetch45 + log-area45 (pid 215, first ~9440 lines) still show, and what this round does about it:
- Glitches now and then: CoreAnimation two frames ahead of the presenter -> 0190 (section above).
- A short judder every few seconds while moving: the panel came up at 60 Hz in every boot since 2026-12-16 (0169:
  16703-16721 us; some boots of 2026-12-15 were at 90 Hz, ~11121 us: the mode Android had when iOS was started),
  while CoreAnimation's vsync is the 60 Hz timer (16667 us, "0171 vsync every 16667 us (panel 16721 us,
  sweetfb_vsync_div 0)"): ~54 us a frame ahead, a full sweep through the refresh every ~5 s. -> **Patch 0191**
  (xnu/patches/0191-mt6768-fb-vsync-locked-to-60hz-panel.patch, after 0190): with a panel at 15000-18000 us and no
  sweetfb_vsync_div given, sweetfb_vsync_div 1 by default (0171's lock: one notification a refresh, in phase with the
  frames done). 90 Hz panels keep the timer. sweetfb_lock=0 = as before (fits the full boot-args line with
  `payload-set.py --unset sweetfb_hz`). Checked: applies after 0189 + 0190, stub syntax check without new warnings.
- lskdd started 765 times in this boot (~1/s from the 4th minute on, each with an xpcproxy: 1110 xpcproxy execs),
  exiting at once (FairPlay off): CPU 0 12-22 % busy at idle, short-lived processes up to ~11 %. -> added to
  /var/sweet/svc-disable in drop-air31 (services table); sweetsvc writes it from the boot with the drop, launchd
  honours it from the boot after. root.cmd cats launchd's disabled.plist to check (sweetroot.log).
- Start (first ~60 s): all 8 CPUs 80-87 % busy; the warm-up holds compile_lock for each build (~70 ms) and the
  drawing thread's own builds wait behind it: worst buffer 238.6 ms, 8-10 fps moving while it runs (14.3 s).
  PridePosterExtension crashed 6 times (SIGSEGV far 0x18 in MPSAutoCache: MPS initWithCommandBuffer: returns nil,
  known), each launch with a 160 ms GPU chain (another poster: 110 ms x4); ReportCrash 25-82 % of a CPU. Not this
  round: a warm-up that lets the drawing thread go first (lock released between translating and compiling, or builds
  only while the drawing thread is idle); MPS for PridePoster.
- GPU near its limit in heavy moments: replay windows "256 chains in 110-130 ms: GPU 100-115 ms" (~90 %); the first
  by-hand window after 12 idle minutes 23 % late frames (commit 17, encoding 30, GPU 31) at 51.2 fps, then 8 %. Its
  first 8 frames had 16-20 ms of encoding (13 passes, 64 draws, ~300 us a draw: cold after the idle). Next study: which
  passes (blur, materials) carry the GPU time in transitions.
- Not graphics, seen on the way: assetsd crashed 4 times (signal 6): the Photos widget shows "No content available";
  contextstored once; 132 "hfs_clonefile: cluster_write failed - 34". nanotimekitcompaniond still respawns every
  ~10 s (114 execs; a user agent, sweetsvc does not reach it). CollectionsPoster 12-21 % of a CPU during the replay
  (no thread profile: sweetprof covers backboardd.orig and PosterBoard).
- Round: xnu.yml once for both (0190 + 0191 in one kernel), payload-metal24-720sb.bin with `--expect "(0190)"
  --expect "(0191)"`, drop-air31 (204 recipes, svc-disable with lskdd, root.cmd cat of disabled.plist). Read in
  fetch46: "0171 vsync every 167xx us (panel 167xx us, sweetfb_vsync_div 1): in phase ... (0191)"; never-shown swaps
  every 10 s (0190 line) against fetch45's 4-9; late frames / fps; lskdd execs (expected the same in the first boot
  with the drop, 0 from the next).

### 2026-12-18 — air_fetch46 (payload-metal24-720sb + drop-air31): 0190 works, 0191 idle at 90 Hz; research; 0192 written
- 0190: never-shown swaps 0-4 every 10 s (18 in all) against fetch45's 4-9; copy out of the surface ~2.9 ms, into the
  panel ~1.8 ms; no error, no GPU fault or reset in the whole boot.
- 0191 did not engage: "panel 11127 us ... a timer, the panel is not at 60 Hz". Android was at 90 Hz when iOS was
  started (after an Android reboot the refresh rate goes back to automatic). Next boot: `adb shell settings put system
  peak_refresh_rate 60.0` and `min_refresh_rate 60.0` first (then into go-ios.sh if it helps).
- Smoothness as fetch45: first ~15 s (warm-up of 204 pipelines) 18-23 % late frames, then 6-11 %, almost all "commit
  late" (CPU side, CoreAnimation). lskdd: 0 starts (was 765), xpcproxy 247 (was 1110). Crashes as before: PridePoster
  9 (MPS), assetsd 3, contextstored 1.
- Research (iosonand.com did not open; Reddit nothing new). Read: UniXNU-merlinx + MaliMetal (Dracen-W, same MT6768,
  same xnu-8796.141.3 / 20H392), HakiOS-MTK (suchit-7x/hakios-xnu-kernel: userland/src/redwoodmetal.m,
  mtkloader/mtkloader.c), Entity1313/hakitos-poco-c75-lake-, iDroid release notes (Mali-G52 refused there: its Vulkan
  lacks 1.2 features, so the native path is the right one). Next fixes, most useful first: (1) two core clusters so
  XNU knows the A75s (merlinx, verified on the phone) -> 0192; (2) pipeline cache on disk (iDroid keeps it between
  boots; here 11.1 s translating + 2.6 s compiling every boot) -> air32; (3) thread priorities (iDroid: GPU threads on
  the big cores, background below the window server; mostly follows from 1); (4) 90 Hz judder: Android at 60 Hz
  first, a kernel patch only if that is not enough (MediaTek changes the rate in video mode through the DSI VFP);
  (5) PridePoster: MPS walks Apple8..Apple2 and gives up if none answers; here Apple2/3 already answer yes, so the nil
  more likely comes from the missing methods of M5; quick fix: PridePosterExtension out of metal.allow; (6) per-frame
  cache cleaning: iDroid stopped flushing ~76 MB of lines a frame on Mali-G52, count ours; (7) display overlay double
  buffer (merlinx: address latched at the next frame start, then FME_CPL): the presenter's 5-6 ms wait, later;
  (8) the CPU clock under XNU never read (HakiOS: LK leaves the A75s at 1087 MHz) -> a log line in 0192.
- Rounds proposed: 47 nothing to build (Android at 60 Hz, PridePoster out of metal.allow); 48 kernel 0192; 49 air32.

### 2026-12-18 — 0192 written (round 48): two clusters (6 E + 2 P), UI work prefers the A75s; the CPU clock said
- xnu/patches/0192-mt6768-amp-two-clusters.patch (after 0191; its header has the details): SWEET.h __ARM_AMP__ 1
  (was NO_ECORE), MAX_CPU_CLUSTERS 2 -> the Edge scheduler (macOS-target kernel). Cluster type from the MPIDR (Aff1
  6-7 = P) when the ADT says 0, so the payload's old ADT is fine; mkadt.py writes 'E'/'P' too.
- Found in the xnu-8796 sources, not in merlinx: Edge without CLPC keeps every thread group on pset0 (the E cluster,
  CPU 0 is an A55) and forbids E->P migration and steal, so the A75s would only run the bound threads. 0192 does what
  sched_perfcontrol_thread_group_recommend() does for CLPC's "P": every thread group (present at start and created
  later) prefers P for FIXPRI/FG/IN/DF, UT and BG stay on E; spill P->E by the Edge defaults (weight 64, at once to an
  idle A55). Same shape as the A11 (2 P + 4 E).
- merlinx's IPI panics (wait_while_equals32) were cores that never took a first IPI: SweetCPU::initCPU already sends
  the self-IPI and startAll already calls ml_cpu_init_completed().
- Clock: "SWEET CPU: clock at start / after 60 s: A75 ARMPLL_L N MHz, A55 ARMPLL_LL N MHz, bus CCIPLL N MHz (0192)"
  (apmixedsys 0x1000c000 + 0x20c/0x21c/0x22c, read only).
- Boot-args: sweetamp=0 one cluster as before, sweetamp=2 two clusters with nothing preferred, sweetcpuclk=0 no clock
  lines; sweetbig=- / sweetfb_cpu=-1 unbind the render thread / the presenter (both on the A75s since 0170/0146).
- Checked here: applies after 0001-0191 (git apply on xnu-8796.141.3); the new SweetCPU.cpp and thread_group.c code
  syntax-checked with stub headers (-Wall -Wextra -Wformat=2 -Wshadow, no warning). Not built yet.
- Round 48: xnu.yml -> payload-metal25-720sb.bin (`repayload.py payload-metal24-720sb.bin K/kernel.development.sweet
  payload-metal25-720sb.bin --expect "(0192)"`), same drop-air31, Android at 60 Hz first. Read: the "SWEET AMP"
  lines (cluster 0 E mask 0x3f, cluster 1 P mask 0xc0), the clock lines, no panic; late frames / "commit late"
  against fetch46 (6-11 % after the warm-up), the warm-up time (14.3 s), per-CPU busy (A75s no longer idle apart from
  the two bound threads); by hand: smoother or not.

### 2026-12-18 17:35 — round 48 observed (air_fetch48 + log-area48, payload-metal25-720sb = 0192, drop-air31): worse
- 0192 came up as meant: "cluster 0 type E, 6 CPUs (mask 0x3f)", "cluster 1 type P, 2 CPUs (mask 0xc0)", "prefers the
  P cluster 1 ... 5 thread groups so far"; no panic, 0 GPU faults/resets. 0191 now engages (Android set to 60 Hz
  first): "0171 vsync every 16716 us (panel 16716 us, sweetfb_vsync_div 1) ... the panel is at 60 Hz (0191)".
- **The clock (new): "A75 ARMPLL_L 849 MHz, A55 ARMPLL_LL 1699 MHz, bus CCIPLL 855 MHz", the same after 60 s.** The
  A75s run at half the A55s' clock: go-ios.sh's performance governor on policy6 (2.0 GHz) does not survive the jump
  (the big cluster is powered off before it; guess: MediaTek's cpufreq drops it to its lowest OPP then). So since
  0146/0170 the presenter and the render thread have been bound to the slowest-clocked cores.
- Result: backboardd pid 55, ~2 minutes of air10: 28-40 % late frames every 10 s (fetch46: 6-11 %), 155-206 frames
  (fetch46 ~260-280); causes "our encoding" 48-67, commit late 1-6 (fetch46 15-20). Warm-up 204 pipelines 16.7 s
  (fetch46 14.3 s). PRF: CPUs busy 0:22-25 1:11-15 2:7-13 3:5-7 4:3-6 5:3-4 **6:80-84** 7:43-48 -- the UI/default work of
  SpringBoard etc. now preferring P piles onto CPU 6, where the render thread is bound, on an 849 MHz A75; the A55s
  idle. Fewer late commits (SpringBoard on P) but the render thread starved.
- Next: 0193 = the A75s to 2.0 GHz from the kernel (HakiOS-MTK redwood_mtkkeys.c cpufreq_set: Vproc11/VSRAM up through
  the MT6358 pwrap, then ARMPLL_L; verified there on MT6768), then two clusters again with the render thread not bound
  (sweetbig=-). Until then: payload-metal24-720sb (or sweetamp=0), Android at 60 Hz before the jump.

### 2026-12-18 18:00 — 0193 written (round 49): the A75s to 2.0 GHz, from the phone's own OPP table
- User (2026-12-18): solutions from other projects are fine, **but always adapted to the Moto G05** -- check every
  value against lamu itself (lamu-info.tar.gz: live.dts, dmesg, modules) before using it.
- lamu's own table (live.dts cluster1_opp = opp_table1, A75s): 850 MHz 0.675 V (log-area48's 849 MHz = this lowest
  OPP), 909/0.7, 998/0.73, 1087/0.7675, 1176/0.8, 1295/0.8437, ..., 1800/1.03125, 1850/1.05, 1900/1.0625, 1950/1.075,
  2000 MHz/1.0875 V. Android runs MediaTek's CPU_DVFS + mediatek_eem + mtk_ppm_v3 modules (EEM lowers voltages per
  chip). The A55s at 1699 MHz are already their top on this phone.
- xnu/patches/0193-mt6768-a75-2ghz.patch (after 0192): bsd/dev/sweet_keys.c (owner of the pwrap WACS2 channel), once
  all CPUs are up: logs ARMPLL_L, Vproc11, VSRAM11, tracking; if PLL /2 at 700-1300 MHz and sane steps, voltages up
  in <= 100 mV steps (VSRAM first, Vproc <= VSRAM <= Vproc + 200 mV, VSRAM ends 100 mV over, max 1.11875 V; each read
  back), then ARMPLL_L to 2000 MHz (VCO under /2, then /1). Default step 96 (1.100 V, table + 12.5 mV, as HakiOS-MTK).
  Boot-args sweetbigmhz (0 off, 1 say only, 1087-2000) and sweetbigstep (80-99). Registers checked against Linux
  mt6358 registers.h. Simulated against a fake PMIC (with and without tracking): order and limits hold.
- Run: xnu 50353862267 on giro48 (0192 + 0193). Round 49: payload-metal26-720sb.bin = that kernel, metal24's ADT and
  boot-args, drop-air31, Android at 60 Hz. Read: "SWEET BIGCLK ... (0193)" lines, 0192's "clock after 60 s" (A75
  ~1999 MHz), CPU 6 busy, late frames against fetch46 (6-11 %) and fetch48 (28-40 %), phone temperature.

### 2026-12-18 18:45 — round 49 observed (air_fetch49 + log-area49, payload-metal26-720sb = 0192 + 0193, drop-air31): 2 GHz works, smoothness does not change
- 0193 did what it should: "A75s at 849 MHz (CON1 0x8110589d), Vproc11 step 24 (650 mV), VSRAM11 step 56 (850 mV, set
  64), tracking 0x6; 8 CPUs up", then "A75s now at 1999 MHz (CON1 0x133b13), Vproc11 step 96 (1100 mV), VSRAM11 step 99
  (1118 mV)"; 0192's line after 60 s: A75 1999 MHz, A55 1699 MHz, bus 855 MHz. No panic, 0 GPU faults or resets. The
  warm-up took 9087 ms (round 48: 16696 ms; fetch46 15405 ms): the faster A75s halve the pipeline builds.
- Smoothness as round 48: 25-44 % of frames late in the 10 s windows (round 48 28-40 %, fetch46 6-11 %), almost all
  "our encoding"; 188-341 frames a window. CPUs busy: 6 at 75-96 %, 7 at 38-67 %, the A55s 4-30 % (up to 95 % at start).
  So the clock was not the cause: 0192's preference puts the UI work of every process on the two A75s, where the drawing
  thread is bound (CPU 6), and it waits there. In fetch46 (one cluster, A75s at 849 MHz) the same thread had CPU 6 more
  to itself.
- After the power key (screen off) CPUs 6-7 read 0 % and lskdd starts again ~1/s (5208 execs in log-area49), although
  launchd's disabled.plist has it disabled (fetch46: 0, no screen off there). To look at later.
- Next boot, no build: payload-metal26a-720sb.bin = payload-metal26 with `--set sweetamp=0` (one cluster as in fetch46,
  A75s at 2 GHz from 0193); payload-metal26b = `sweetamp=2` (two clusters, nothing preferred: the A75s run only the bound
  threads). Both `--unset sweettouch --unset sweetkeys` (their default is 1) so the line fits (591 bytes). 26a first.

### 2026-12-18 19:00 — air32 written (round 50, not built): pipeline translations on disk; PridePoster off Metal
- Luca (18:18): "nel mentre portiamoci avanti sul passo successivo" -- the step after the kernel rounds, as proposed on
  2026-12-18 (fetch46 research, item 2): the warm-up's translations kept between boots.
- Research: HakiOS-MTK mali-native cbf4dcc / 7b017da / 0891deb (a stage cache keyed by FNV-1a of everything a compile
  takes: stage, entry, module, constants by index, the switches that change a compile, format version; filled on a Mac
  -- not possible here, the QuartzCore library stays on the phone); Mesa's util/disk_cache + panfrost pan_disk_cache.c
  (build identity + inputs in the key, nir_serialize). Mesa's own cache is not used: air-ios builds with
  -Dshader-cache=disabled and panfrost_disk_cache_init needs an ELF build-id (Mach-O has none: it would assert).
  Measured on this phone: air_fetch45 "202 pipelines in 14320 ms: 10.8 s translating, 2.6 s compiling"; round 49
  (A75s at 2 GHz) 9087 ms. The translation is the step before the compile, our own frontend's output, so the cache is
  ours: tools/air/sweet_air_cache.c + patch-air.py air32_mesa (rwa_render_create: key, lookup, else translate + store).
- Lamu-specific: records in /var/tmp/aircache (on the userdata partition iOS lives in; not "sweet*", which sweet-boot
  copies into the outbox); one record per stage, ~400 expected for the 204 recipes. The translator's only switches
  come from /var/sweet/air.args (air_fetchtest, air_nocompact, air_nopred), so the whole file is in the key.
- Checked: the step applies to the simulated air tree (patch-air.py mesa on hk fa0e15f + air25); the struct sizes in
  the _Static_asserts are those of arm64-apple-ios16 (clang -target, nir_air.h as patched: 104/128/24/56). A host test
  of the record code (stub NIR, real blob/ralloc/sha1) was written but auto mode refused to run it: not run. The CI build
  is the first compile.
- PridePosterExtension off Metal: the phone's metal.allow is tools/metal-allow/apps + AegirPoster + PridePosterExtension
  (444 bytes, installed by the metal15 drop); drop-air32 is made with allow=AegirPoster (423 bytes): Pride falls back to
  its CPU drawing (fetch46 item 5; 9-13 MPS crashes a boot).

### 2026-12-18 20:05 — round 50 observed (air_fetch50 + log-area50, payload-metal26a = sweetamp=0 + 0193, drop-air32)
- One cluster of 8 ("sweetamp=0 ... all cores scheduled as equals"), A75s at 1999 MHz after 60 s. No panic, no
  backboardd crash. Luca: no excess heat, fluid, some stutter in transitions.
- Smoothness: 4-9 % of frames late in the replay windows (one 16 %), 260-463 frames a window; fetch46 6-11 %, rounds
  48/49 25-44 %. Now mostly "commit late" and some GPU. Best so far.
- air32 works: "pipeline cache in /var/tmp/aircache/e00ec348...-v1 (new)"; first process after the drop already "267
  read in 134 ms, 141 not there, 141 written; 0 unusable" (stages shared between recipes), warm-up 8386 ms (5.6 s
  translating). The restarted backboardd after the replay (log-area50 line 9551) is not in the fetch's sweetair.log
  tail: the full-hit warm-up is still to be measured (next boot). [Corrected below: line 9551 is round 49's boot.]
- PridePosterExtension out of metal.allow (423 bytes installed) did not stop its crashes: 28 lines, same SIGSEGV far
  0x18 -- MPS crashes without a device too. Needs another fix. [Corrected below: those lines are round 49's; in round
  50 it started once and did not crash.]

### 2026-12-18 21:30 — fetch50 read for the late frames; round 51 written: 0194 + drop-air33 (not built yet)
- **Corrections to round 50**: the log area is a ring; round 50's boot is its first ~4250 lines (slide 0x3dc000, the
  "one cluster (sweetamp=0)" line). The 28 PridePosterExtension lines (7 crashes x 4 lines, slide 0x4301c000) and the
  backboardd at line 9551 (pid 438) are round 49's boot, also in log-area49. In round 50 PridePosterExtension started
  once (line 1371) and did not crash: out of metal.allow is the fix. No second backboardd in round 50, so the warm-up
  on a full cache is still to be measured. (sweetnull is only 0048's /dev/null tee, it stops nothing.)
- Moving fps (air2 pace, pid 214): replay 57-59; by hand (the last window) 55.6, 469 frames, 5 of them 67-210 ms apart.
- Late frames (air10, 77 told): most 21-27 ms apart (one refresh missed). "Commit late": commit 20-27 ms after the
  last one, encoding 1-6 ms, GPU 3-13 ms. "GPU": 12-16 passes / 91-112 draws, GPU 14-16 ms. "Our encoding" 8 (one of
  22 ms, 13 passes, next to "air3: a kept 16 MB thread for the render-server").
- The long ones (by hand): next to pipelines still built on the drawing thread (rwm perf "24 pipelines in 84 ms", "1
  made, 55 ms translating"); a long power press that started Siri (210.7 ms frame, kernel 5126.86 s: "exec Siri",
  GPU idle 2.1 s); the Photos chain (assetsd sig 6, then PhotosFileProvider, fileproviderd, MobileSlideShow sig 6, la50
  4012-4088) with ReportCrash at 71-76 % of a CPU for ~20 s. assetsd is not graphics: later.
- Display thread by hand (metal17 waits): running or runnable 20 % of the samples, waiting 79 % (63 % in its run loop,
  14 % for sweet-air-display's encoding); PRF T: 50-58 % of backboardd's samples on CPU 6 (0170's binding). The sampler
  sweet-waitprof takes 436-463 samples a 10 s (~9-10 % of a CPU) and suspends the display thread every 8 ms of its
  running: about once a frame at 60 fps. metal19 found it costs nothing measurable at 26 fps; not measured since.
- Research: HakiOS-MTK fa0e15f (kernel/overlay/iokit/Kernel/MiniIOMobileFramebuffer.cpp, docs/boot-args.md): fb_queue
  "CoreAnimation draws on a clock of its own, and a SwapEnd held past its next tick makes that tick late, the clock
  going on from there" (28 % of their frames over 16.7 ms with two queued, 33 % with one); fb_beat paces frames to
  their own beat; inject_sb.c touch_lat times SpringBoard's run loop turn and CoreAnimation commit. Ours: SwapWait
  returns at once since 0190 and the sampler shows no SwapEnd wait. XNU's thread_dispatch() computes each thread's
  scheduling latency (made runnable or preempted -> dispatched) for CLPC (machine_thread_going_on_core): 0194 reads it.
- merge-recipes.py air+fetch48 (x3), 49, 50: 2 recipes new (204 -> 206; 3 with a piece missing left out).
- **0194** (xnu/patches/0194-sweet-one-cluster-default-and-display-waits.patch, after 0193): sweetamp's default is 0
  (one cluster; sweetamp=1/2 still give 0192's two); "SWEET WAIT" every 10 s for each thread 0170 binds (the display
  thread and sweet-air-display): runs, time runnable before them (all, average, longest, what the CPU ran before the
  longest: pid / thread / priority, -1 = idle), waits over 1 and 4 ms, runs from an idle CPU. sweetwait=0: off.
  Checked: applies after 0001-0193; the sched_prim.c code with stub headers (clang arm64-apple-darwin, -Wall -Wextra
  -Wformat=2 -Wshadow): no warning.
- **drop-air33**: air-ios at this commit (206 recipes, code as air32), drop-metal with metal2_run 47572593298,
  allow AegirPoster, abtest "150 air;150 air+noprof;0 air+noprof;replay 45 10": A (sampler on) then B (sampler off)
  twice, each with its replay; by hand in B. Phases 2-3 start backboardd again: the warm-up on a full cache.
- tools/start-ios.sh: Android at 60 Hz (0191 locks only to a 60 Hz panel), the GPU OPP, then go-ios.sh.
- Round 51: `repayload.py payload-metal26a-720sb.bin K/kernel.development.sweet payload-metal27-720sb.bin --expect
  "(0194)"` (boot line unchanged); start with start-ios.sh; hands off ~6 minutes, then by hand (transitions, App
  Library, open and close apps); fetch + log-area.
- Read: "SWEET WAIT" lines per phase (long waits behind other threads -> unbind or keep CPU 6 for it; short ->
  CoreAnimation's own pacing); air10 late frames and causes, A against B; moving fps; sweet-waitprof gone from PRF T in
  B; "!rwm warm-up" time with "N read, 0 not there"; pipelines built by hand.

### 2026-12-18 21:05 — round 51 observed (air_fetch51 + log-area51, payload-metal27 = 0194, drop-air33)
- Boot fine: one cluster by default ("one cluster (sweetamp=0 ...)", the line still says sweetamp=0), A75s 1999 MHz,
  0191 locked (16703 us), no panic, no backboardd crash. Phases: 1 "air" pid 207, 2 "air+noprof" pid 293, 3
  "air+noprof" pid 336 (by hand only ~10 s before the fetch). The log area's newest boot is lines 1-~9830; after that
  round 49's (1218 s, its lskdd loop). Round 51: 0 lskdd, PridePosterExtension started 3 times (once a phase), no
  crash; assetsd 10 crashes, the Photos chain once, contextstored once.
- **SWEET WAIT (0194)**: the display thread (2108 / 4248 / 5744) in the replay 800-1340 runs a 10 s, 13-21 ms
  runnable before them in all (11-24 us average), longest 0.5-2.7 ms, 0-4 waits over 1 ms, one over 4 ms (5.7 ms) in
  the whole boot; ~45 % of its runs start on an idle CPU 6. Its longest waits come after its own process's
  render-server thread (priority 55; the display thread runs at 54) or unnamed backboardd threads at 63, or the idle
  CPU. So the display thread does not wait for CPU 6: the binding is not the cause of the late commits.
- **Sampler A/B**: replay windows A (on) 5-8 % late, 57.8-59.5 fps; B (off) 5-10 %, 55.9-58.8 fps (and 6-8 % /
  55.5-59.0 in phase 3). No difference: sweet-waitprof stays on.
- **Warm-up on a full cache (air32)**: "206 of 206 pipelines built in 2993 / 3006 / 3022 ms"; "412 read in 199-306
  ms, 0-1 not there". Was 8386 ms on the first air32 boot and 16.7 s before air32 and the 2 GHz A75s. What is left is
  compiling (2.4-2.5 s). The first ~20 s after each backboardd start are still 23-42 % late.
- **What the late commits are** (air10 lines, consecutive frames in phase 1): when a frame takes 17-20 ms from its
  commit to done (encoding 3-6 ms + GPU 11-15 ms on the 11-16 pass, 90-112 draw frames of the transitions), the next
  commit comes 1.5-11 ms after that done: CoreAnimation's next frame waits for the one before. A frame of 16.7 ms
  has no room for 4 ms of encoding after the commit plus 12-15 ms of GPU. The GPU frames (GPU 14-16 ms) are the same
  thing seen from the other side. GPU per 256 chains: slot 0 (fragment) 89-113 ms, slot 1 5-7 ms, never both at once.
- lamu-info/gpu.txt: the GPU's signed OPP table reaches 1000 MHz (index 0, 781.25 mV; 950 MHz 768.75 mV), but this
  chip's segment (SegmentID 3) makes the working table start at 823 MHz (737.5 mV). Next candidates: the GPU at
  950 MHz from the kernel (as 0193 did for the A75s: the MFG PLL and the GPU buck, values from lamu itself), or less
  encoding after the commit (HakiOS's runtime records at encode time and runs everything at commit).

### 2026-12-18 21:15 — 0195 written (round 52): the GPU to 950 MHz from the kernel (Luca's choice on the decision card)
- Why: round 51's late frames are the heavy transition frames, encode 3-6 ms + GPU 11-15 ms > 16.7 ms; the GPU time
  is the part left. Luca chose "950 MHz, beyond this phone's segment, with a boot-arg back to 823".
- This phone (lamu-info/gpu.txt): SegmentID 3 = MT6769_SEGMENT (enum in MediaTek's gpufreq_mt6768.h), whose
  segment_upbound 7 starts the working table at signed OPP 7 = 823 MHz; MT6769T (G80) starts at OPP 2 = 950 MHz,
  MT6769Z (G85) at OPP 0 = 1000 MHz, same signed table. The voltages in gpu.txt are EEM's for this chip
  (mediatek_eem probes at 5.3 s in lamu-info/dmesg.txt and pauses GPU DVFS for it; "Aging: Disable, AVS: Disable"):
  823 MHz 737.5 / 850 mV, 950 MHz 768.75 / 868.75 mV; MediaTek's default before EEM is 793.75 mV at 823 and 900 mV at
  950. 0195 uses the VGPU found at 823 + the table's 5 steps to 950 + 5 steps margin (aging margin 18.75 mV + 2 steps,
  as 0193) = 800 mV, VSRAM_GPU 900 mV; ceilings VGPU 950, VSRAM 1050, VSRAM - VGPU 100-250 mV.
- How: MediaTek's own sequence (voltages first, GPU parked on syspll_d3, CON1 with PCW change, 20 us, back to
  mfgpll), post divider rule /4 up to 950 MHz (VCO 3800 MHz, the top of 1.5-3.8 GHz), every voltage read back, the
  parked and the new clock counted; anything unexpected puts Android's CON1 back. The WACS2 channel is now shared by
  the keys thread and the GPU clock (both at 30 s): a mutex in sweet_keys.c. HakiOS-MTK's gpu_raise (fa0e15f
  kernel/overlay/bsd/dev/mtk_keys.c) does the same steps from syspll_d3 with MediaTek's default voltage (913 mV); ours
  starts from Android's 823 and uses this chip's EEM table. Boot-args sweetgpumhz (0 off, 1 say only, 824-1000,
  default 950), sweetgpustep (38-72). Simulated against a fake PMIC/PLL/mux (11 cases).
- What to look for in round 52: "SWEET GPUCLK: GPU from 823 to 950 MHz counted ... (0195)"; GPU errors (chain ended
  with status, MMU fault, hang lines) that round 51 did not have would mean 800 mV is too little at 950 (then
  sweetgpustep=52 or 56, or sweetgpumhz=0); the late-frame percentage and GPU ms per 256 chains (89-113 in round 51)
  against round 51; the phone's temperature (no thermal throttling under XNU).
- Sources: MediaTek v2_legacy gpufreq_mt6768.c / include/gpufreq_mt6768.h (github.com/Badmaneers/kernel_realme_even-6.6,
  drivers/gpu/mediatek/gpufreq/v2_legacy; same table in OnePlusOSS/android_kernel_5.10_oneplus_mt6983 v2), clk-mt6768.c
  (OnePlusOSS/android_kernel_5.10_oneplus_mt6983 drivers/clk/mediatek: MFGPLL 0x248/0x24c, mfg_sel without update
  bit), Linux include/linux/mfd/mt6358/registers.h and drivers/regulator/mt6358-regulator.c (VGPU ELR0 0x1526 / DBG0
  0x151e, VSRAM_GPU CON3 0x1bf4 / DBG0 0x1be2 bits 14:8; Linux reads VGPU back from ELR0), HakiOS-MTK
  oosexgang/xnu-kernel-mtk-helio fa0e15f.

### 2026-12-18 21:55 — round 52 observed (air_fetch52 + log-area52, payload-metal28 = 0195, drop-air33): the GPU did not park; 0196 written
- 0195 read the GPU as expected: 823 MHz counted on mfgpll, MFGPLL CON0 0x1e1, CON1 0x821fa762 (/4, as MediaTek's
  rule), VGPU step 38 (737.5 mV, = ELR0, so DBG0 is live), VSRAM_GPU step 56 (850 mV). It set VSRAM_GPU 900 mV and
  VGPU 800 mV (read back), then parked: "syspll_d3 counted 823 MHz, not 364: the GPU did not park, MFGPLL untouched".
  The safety check did its job; the boot ran at 823 MHz with 800 mV, no GPU error, late frames median 8 % per 10 s
  window (51 windows; round 51: 10 %, 47 windows).
- Cause: mfg_sel needs CLK_CFG_UPDATE (topckgen 0x004) bit 4 written after CLR/SET. I had read the bring-up table of
  clk-mt6768.c (MT_CCF_BRINGUP: no update bits); the production one (MT_MUXPLL_ENABLE 1) has CLK_CFG_UPDATE, 4 for
  mfg_sel, and clk-mux.c writes BIT(upd_shift) after CLR/SET (HakiOS-MTK's gpu_raise does the same). Also means
  0136's syspll_d3 fallback never moved the mux.
- 0196: the update write in 0195's park/return and in mfg_sel_syspll_d3. Round 53 = payload-metal29 (0195 + 0196),
  same drop-air33. Source: github.com/Badmaneers/kernel_realme_even-6.6 drivers/clk/mediatek/clk-mt6768.c (lines
  25-31 and 1001-1002) and clk-mux.c (set_parent, upd_ofs).
### 2026-12-19 00:40 — night work (Luca: "fai tutto tu stanotte per circa 2 ore"): 0197 built, air34 written
- 0197 (DDR level from DVFSRC, read only unless boot-arg sweetddr=N) built by xnu run 50408737832 on giro51 17304dc
  (xnu-kernel digest sha256:9e0f2905...). Register offsets from MediaTek mtk-dvfsrc.c mt6768_regs (DVFSRC_LEVEL 0xdc,
  SW_REQ 0x4) and lamu live.dts (mediatek,mt6768-dvfsrc at 0x10012000).
- The research's "air34 = submit pass by pass" is NOT needed: HakiOS-MTK's air_metal.c rwa_render_draw already flushes
  when the attachments change (flush_on_switch, on by default since their 26 October change, RWA_FLUSH_ON_SWITCH=0
  turns it off; we never set it). The GPU already starts on pass 1 while pass 2 is recorded; what is left in heavy
  frames is GPU time itself (clock 0195/0196, memory 0197).
- air34 is instead panfrost's compiled variants kept on disk (tools/air/README.md "air34"): round 51's warm-up with
  air32 full was 3.0 s, 1978 ms of it variant compiles. Source of the idea and of the key/value layout: Mesa 25
  src/gallium/drivers/panfrost/pan_disk_cache.c (upstream's store/retrieve); identity via LC_UUID as air32.


### 2026-12-19 10:10 — round 54 observed (Luca's air+fetch53 + log-area53, payload-metal30 = 0195-0197, drop-air34): air34 works, MFGPLL ignores CON1; 0198 written
- air34: phase 2 and 3 warm-up 1016 and 1012 ms (round 51: 3.0 s); "compiled (air34): 415 read in 55 ms", none
  unusable. The first boot of the new library took 7.2 s (both caches rebuilt), as expected.
- GPU: 0196's park works (syspll_d3 counted), but after CON1 = 0x822489d9 the GPU counted 823 MHz again; Android's CON1
  went back and reads 0x21fa762 (PCW_CHG cleared). Voltages stayed raised (VGPU ~825 mV, VSRAM ~925 mV) with no GPU
  error. By-hand 10 s windows at 65 % and 82 % late are almost all "the GPU" (148 and 133 frames): the clock matters.
- Cause (likely, 0198 logs it): lamu-info/live.dts gives MFGPLL to FHCTL (fhctl@1000ce00, method "fhctl-sspm", mfgpll
  fh-id 3, no ssc-rate; dmesg "FHCTL SSPM"). With the channel's HP_EN bit set the PLL follows FHCTL's DDS and CON1 is
  only bookkeeping. MediaTek's v2_legacy gpufreq_mt6768.c (GPUFREQ_FHCTL_ENABLE 0 there) writes CON1 directly, but on
  lamu Motorola's Android routes the GPU's PLL through the SSPM's FHCTL.
- 0197 (DDR): DVFSRC starts at level 4 (vcore opp 2, dram opp 1), SW_REQ 0x8, BASIC_CONTROL 0x17b. As GPU chains end
  the level moves by itself among L3 (dram 0), L4 (dram 1) and L9 (dram 2 = top); top only about half the time, in
  one window L3 231 of 256. payload-metal30d (= 30 + sweetddr=2) pins the DRAM request at top for the next test.
- Photos crash: NSInternalInconsistencyException in PhotosUICore ("assetsDataSourceManager.dataSource.numberOfSections
  == 1"), the photo library's data source, not graphics. Square corners in the switcher and Settings: the video stills
  confirm, fetch has 0 quarantined pipelines and 0 skipped draws; to study in air's corner-mask compositing.
- 0198 (xnu/patches/0198-mt6768-gpu-fhctl-hop.patch): MFGPLL's PCW moved through FHCTL's DVFS hop, the AP flow MediaTek
  uses on this SoC; every FHCTL register said before and after; boot-arg sweetgpufh=0 = 0196's parked write only.
  What to look for: "SWEET GPUCLK: FHCTL before: HP_EN ..." (bit 3 set = SSPM owned the PLL, the cause confirmed),
  "FHCTL moved MFGPLL's DDS to 0x2489d9: MON there in N us, 950 MHz counted (0198)", then GPU ms per 256 chains and
  late frames against round 54.
- Sources: github.com/Badmaneers/kernel_realme_even-6.6 drivers/clk/mediatek/clk-fhctl-pll.c (OFFSET_6768_TOP,
  DATA_6768_TOP), clk-fhctl-ap.c (__hopping_hw_flow_v1, ap_init_v1), clk-fhctl-sspm.c; mainline Linux
  drivers/clk/mediatek/clk-fhctl.c (hopping_hw_flow, fhctl_hw_init) and clk-pllfh.c; lamu-info live.dts (fhctl node)
  and dmesg.txt.

### 2026-12-19 10:00 — round 55 observed (Luca's air+fetch55 + log-area55, payload-metal31 = 0198 + sweetddr=2): FHCTL hops, CON1 does not keep a higher PCW; 0199 written
- 0198's lines: "FHCTL before: HP_EN 0 CLK_CON 0x1ff RST_CON 0x1ff SLOPE0 0x6003c97 SLOPE1 0x6003d2c; MFGPLL channel CFG 0
  UPDNLMT 0 DDS 0 DVFS 0 MON 0; CON1 0x821fa762": FHCTL did NOT own MFGPLL (my round-54 guess was wrong). The hop
  worked ("MON there in 10 us", MON 0x2489d9), but after the write-back CON1 still read 0x821fa762 and 823 MHz was
  counted; the way back wrote Android's 0x821fa762 and it read 0x21fa762. Round 54's parked write behaved the same.
  Reading: a higher PCW written to CON1 does not stay (never lands, or is put back), Android's own does. Android's
  gpufreq_mt6768.c writes CON1 the same way and checks the count, so on Android the write stays: something differs
  under XNU (a firmware or secure-side guard; not known yet).
- sweetddr=2 again: L9 in every block; GPU 823 MHz (796 in 40 of 1148 blocks), no GPU error.
- Luca: back from the App Library to home, icons and labels blurred/grainy for about 1 s (photo; known since 12/12 as
  "grainy zoom"); keyboard cut on the right (360 pt screen width vs a 375 pt layout).
- 0199 (xnu/patches/0199-mt6768-gpu-fhctl-hold.patch): the clock counted while FHCTL holds the channel; at the target
  the channel stays under FHCTL (HP_EN bit 3 on, CON1 untouched); otherwise CON1 probed at microsecond steps with the
  target and 800 MHz, and with PCW_CHG cleared then set (edge); a write that stayed is then done for real. What to look for: "FHCTL holds MFGPLL at DDS 0x2489d9: ... N MHz counted (0199)" and, if not 950,
  the two "CON1 probe" lines.

### 2026-12-19 10:40 — round 56 observed (Luca's air+fetch56 + log-area56, payload-metal32 = 0199): 900 MHz with FHCTL holding; CON1 drops high PCWs; 0200 written
- "FHCTL holds MFGPLL at DDS 0x2489d9: MON there in 10 us, 900 MHz counted (0199)" (HP_EN 0x8 while held): the PLL
  follows FHCTL, the first GPU clock over 823 under XNU, but 900 rather than 950; 0199's 950 +-5 % rule let it go and
  the boot ran at 822/823 MHz, no GPU error.
- CON1 probes (GPU parked): target 0x822489d9 -> read 0x21fa762 at once (unchanged); 800 MHz 0x821ec4ec -> 0x21ec4ec
  at once (taken); target with PCW_CHG 0 then 1 -> unchanged. A PCW above some limit is dropped as it is written (a
  hardware limit, likely this chip's segment; not a firmware putting it back), lower ones go through. FHCTL's DDS is
  not held to it (900 reached), though something still stops it short of 950 (PLL limit or proportional error: 0200
  tells).
- 0200: holds 925/900/875 too, counts each, keeps the lowest DDS within 1.5 % of the best count (if > 3 % above 823).

### 2026-12-19 11:20 — round 57 observed (Luca's air+fetch57 + log-area57, payload-metal33 = 0200): GPU at 900 MHz all boot; 0201 written, not built yet
- "counted 900/900/900/875 MHz for 950/925/900/875 asked" then "GPU from 823 to 900 MHz, MFGPLL held by FHCTL at DDS
  0x229d8a ... VGPU step 48 (800 mV), VSRAM_GPU step 64 (900 mV) (0200)": the PLL saturates at a VCO of ~3600 MHz at
  /4; 562 blocks of 256 chains at 900 MHz, no fault, no reset.
- Against round 55 (823 MHz, DDR at top, same drop and abtest): late frames 12.8 -> 8.9 % (979 -> 617 of ~7000),
  GPU-caused 211 -> 109, commit late 635 -> 404, the slowest quarter of 10 s windows 16 -> 7 %; heavy frames' GPU time
  5-10 % lower (16 passes/100 draws 13.6 -> 13.0 ms, 12/90 13.9 -> 12.9).
- Luca (11:16): "vedo ancora gli stessi scatti/lag". The frames that stutter (widgets page, transitions: 16 passes,
  100-160 draws, 13-29 ms of GPU) need about half the GPU work, not 5-10 %. The clock chase stops here: 0201 (950 at
  /2, xnu/patches/0201-mt6768-gpu-posdiv2.patch) rides along with the next kernel change, no boot of its own. New daily
  base: payload-metal33 + drop-air34. Next: per-pass GPU cost of the heavy frames (kernel chain times) and an AFBC check.

### 2026-12-19 12:10 — air35: QuartzCore's second target on every pass (no memoryless, as metal2), chain tags with layouts
- fetch57's slow chains (sweetmalislow=1000, capped at 20 a second) are mostly full-screen 720x1604 fragment passes,
  median 2.0 ms, up to 7.3 ms; 2327 of 8354 fragment chains are full-screen. air18 says each such pass has TWO colour
  attachments: [0] the target (load 1/2, store 1) and [1] fmt 80 720x1604, load DontCare, store Store.
- [1] is CoreAnimation's tile scratch (NOTES 2026-12-01 23:30: on metal2 it was storage 3 = memoryless). On air every
  texture reports storage 0 whatever was asked (hakiosmetal.m), the device has no -supportsMemorylessRenderTargets of
  its own (Apple's _MTLDevice answers for feature profile 0), and panfrost writes back every target with a write mask
  (pan_helpers.c panfrost_set_batch_masks_blend): ~4.6 MB of RAM writes per full-screen pass for an image nobody reads.
- Precedent on this phone: metal6b/metal7 (NOTES 2026-12-02 01:00): answering NO made QuartzCore drop the scratch from
  every pass; fragment time of the slow chains 13.8 -> 6.3 s in the same 79 s replay. Arm's guidance agrees: a target
  that is not needed after the pass should not be stored (developer.arm.com "Picking the most efficient load/store
  operations", "Mali performance 2: how to correctly handle framebuffers").
- fp16 (metal8's other halving) is already native on air: air_to_nir keeps `half` as 16-bit NIR (air_nir_bit_size,
  GLSL_TYPE_FLOAT16), and Bifrost compiles it as such; nothing to do there.
- air35 (tools/air/README.md "air35"): HakiosMetalDevice answers supportsMemorylessRenderTargets NO under
  SWEET_NO_MEMORYLESS (SweetMTLDriver's default for every process; /var/sweet/memoryless or the abtest token "memless"
  gives Apple's answer back); chain tag + " rt<layout><c|p|w|d>,..." and " t<us>". Checked: patch-mesa + patch-air
  mesa/plugin apply on a clean Mesa 25.0.7; the new tag code compiled with stubs (clang -Wall -Wextra -Wformat=2
  -Wshadow): no warning.
- drop-air35: abtest "150 air+memless;150 air;0 air;replay 45 10": phase 1 = as today (scratch on), phase 2 = without,
  same scripted touches each; phase 3 stays without. Read: "air35:" answers per phase; air18 "pass with 1 colour
  attachment" in phases 2-3; slow-chain fragment time inside each replay window; air10 late frames A vs B; the rt flags
  of the full-screen chains (AFBC or not).
- Built: air-ios 50482213266 (905ef45, push run on macos-15, 2.5 min; job log: "patch-air plugin: air35 in"); drop-metal
  50482526483 -> artifact drop-air35 (sha256:d1ebc7fc..., 12670829 bytes; metal2_run 47572593298, allow AegirPoster,
  abtest as above). Round 58 = payload-metal33 (no kernel change; 0201 still waits) + drop-air35: hands off ~6
  minutes, then by hand; fetch + log-area.

### 2026-12-19 12:05 — round 58 observed (Luca's air+fetch58 + log-area58, payload-metal33 + drop-air35): the scratch target is gone, heavy frames ~30 % less GPU
- Drop installed ("16 file(s) installed, 0 problem(s)"); phases 1 "air+memless" pid 214, 2 "air" pid 295, 3 "air" pid
  331; replays ran in all three (79.1 s each). Warm-up 7.7 s in phase 1 (new drop: caches keyed by the library's
  identity), 0.95 / 0.91 s after.
- "air35: supportsMemorylessRenderTargets asked, answering 0 (Apple's table for this profile: 0 ...)" in every phase:
  Apple's _MTLDevice already says NO for feature profile 0, so the "memless" phase answered NO as well and was no A
  phase. Yet from this drop QuartzCore's full-screen passes have ONE colour attachment ("pass with 1 colour
  attachment(s): [0] fmt 80 720x1604", round 57: 2 on every pass; the 776x24 status-bar passes keep 2). So
  QuartzCore did not see Apple's answer before (it took memoryless as there while HakiosMetalDevice had no method of
  its own; how exactly is not known). The comparison is therefore round 57 (same payload-metal33, same replays).
- Replays, round 57 -> 58: late frames 6.6/6.6/6.2 % -> 5.1/4.3/5.3 %; GPU-caused late frames 35+42+5 -> 0+0+0; GPU
  busy 25-26 % -> 20 %; logged slow fragment chains (>1 ms, capped 20/s, ~830 per replay both rounds) 2.7 -> 1.35 s,
  median 2.0 -> 1.5 ms, over 5 ms ~250 -> 0. Heavy frames (air10, 14-16 passes, >= 90 draws): GPU median 13.3 ->
  9.4 ms, p90 14.9 -> 12.0. What remains late is "the commit came late" (CoreAnimation's CPU side) and our encoding.
- No GPU fault or reset; crashes only assetsd (known, photo library) and BatteriesWidget once.
- New chain tags (phase 3, last 89 s): every full-screen fragment pass is "720x1604 ... rtLpw": the IOSurface
  framebuffer, LINEAR, preloaded from memory and written back (4.6 MB each way); a heavy frame enters it ~5 times (15
  passes, 5 of them full-screen), ~1.5 ms each: about 7.5 of the 9.4 ms. Offscreen targets are AFBC (A..). Next lever:
  those re-entries (an AFBC copy of the framebuffer for the frame's passes with one copy out at the end, or passes
  limited to the area drawn).
- New daily base: payload-metal33 + drop-air35.
- Is the framebuffer re-entry bandwidth or shading? Panfrost preloads colour with the INTERSECT frame shader and no
  forced clean writes on a linear target (pan_fb_preload.c, pan_desc.c), so only tiles with geometry are read and
  written; CRC is off in our build (__APPLE__, 27 October). Per pixel a 720x1604 Lpw pass (1.53 ms / 1.15 Mpx) is not
  slower than a 693x807 AFBC clear pass (1.12 ms / 0.56 Mpx), so shading may weigh as much as memory. air36 measures
  pass by pass with labels before choosing (AFBC copy of the framebuffer vs cheaper shaders).
- air36 (tools/air/README.md "air36"): air26's pass timer also by the abtest token "passtime".
- Built: air-ios 50484538235 (16ef853), drop-metal 50484833581 -> drop-air36 (sha256:5484ae86..., abtest "200
  air+passtime;0 air;replay 45 10", metal2_run 47572593298, allow AegirPoster). Round 59 = payload-metal33 + drop-air36
  when Luca wants it; read the "air26: #N" tables of phase 1 (which labels own the 720x1604 passes) and phase 2 against
  round 58.


### 2026-12-19 21:25 — evening research (Luca: "documentati fino alle 23:59", GitHub allowed); air37; payload-metal33g
- **Glitch report** (Luca 20:49 UTC, most likely round 59 = payload-metal33 + drop-air36; no fetch/log-area yet): only
  the light-blue wallpaper, everything else (icons, numbers, the whole UI) solid coloured squares (purple, red),
  glitching. Suspects, not confirmed: (1) the GPU at 900 MHz / VGPU 800 mV with no thermal throttling under XNU (an
  unstable GPU gives wrong tiles: squares, flicker); (2) texture sampling giving one colour per texture (constant
  coordinates or the smallest mip: each icon its own flat colour), which would point at air, not the clock. air36's
  passtime code read again: a flush + fence wait in place of a flush, nothing that changes what is drawn (air26 ran on
  12-15 without trouble). The air caches are keyed by the library's LC_UUID (a new drop starts empty) and checked by
  SHA-1: a stale cache is unlikely. Quarantine hides draws, it does not colour them. Asked: the photo, fetch +
  log-area of that boot, when it happened (first 200 s = passtime phase, or later) and whether the next boot had it.
- **payload-metal33g-720sb.bin** (/mnt/project-files/giro59/, sha256 967a328d...): payload-metal33 with sweetgpumhz=0
  (0195 returns before touching anything: Android's 823 MHz and voltages), sweetamp=0 removed (default since 0194) and
  sweetprof=backboardd.orig (PosterBoard dropped) to fit the boot line (593/607 bytes); only the boot line differs.
  Only for the case the squares come back on payload-metal33: if they go away at 823 MHz, it is the clock.
- **air37** (e1431f6; tools/air/README.md "air37"): our HakiOS pin fa0e15f (12 Nov) draws every pass into level 0 of
  slice 0 whatever the attachment names, silently. HakiOS-MTK 274cb80 (17 Nov, not in our pin) found the iOS 27 window
  server blurring level by level of one texture. air37 only says it ("air37: pass #N into attachment I at level L ...",
  first 24, then every 1024th), for the grainy icons after the App Library. Built: air-ios 50540432165, drop-metal
  50540681196 -> **drop-air37** (sha256:eb4e0fa7..., abtest "150 air;0 air;replay 45 10": no passtime phase, so if the
  squares come back with it, passtime is cleared).
- **air38** (e893eec; README "air38"): 274cb80 itself brought to our pin (render surface per level, pass of the level's
  size; only passes naming a level other than 0 change; air.args air_levels=0 off). Plug-in half checked with
  clang -fsyntax-only (stub Apple headers); library half applies on a fresh Mesa 25.0.7 + patch-mesa; both compiled by
  CI. Built: air-ios 50541159196, drop-metal 50541451212 -> **drop-air38** (sha256:e4e6bb2a..., same abtest "150 air;0
  air;replay 45 10"). **Next round = payload-metal33 + drop-air38** (metal33g instead if the squares came back).
  Read: "air37:" lines (none = iOS 16 does not draw into levels: the grainy icons are elsewhere), "air38: ... on",
  whether the icons after the App Library are sharp, the usual air10/rwm lines vs round 58.
- **Late frames, round 58 data again** (no new boot):
  - air10 detail lines: 134 heavy frames (>= 6 passes) with a late commit, the commit 23.8 ms after the previous on
    average, their own commit->done 13.8 ms. The light "late" ones (1 pass, 3 draws, 30-50 ms apart) are content
    changing at 20-30 fps, not stutter.
  - PRF in the 26 replay windows: backboardd ~29 % of one CPU (display.primary 12684 samples, sweet-air-display 11381,
    render-server 3071) plus the sampler sweet-waitprof 11469 (~10 % of a CPU on its own). Leaf PCs: 89 % in
    libsystem_kernel's trap stubs (kernel time, Mach messages), 3.6 % libsweet-air, 0.3 % libsweet-air-metal: our
    Mesa/air code is not where the CPU goes. Kernel side (KC): mach_msg to kernel objects (IOKit connect_method,
    mach_vm_read_overwrite = the sampler), SweetMali externalMethod/syncobjWait, log file writes (~480 samples).
  - "rwm waits: until completed x150 1000 ms / 5 s" = HakiOS's completion queue fencing each buffer, off CA's thread.
  - The kernel queue already spins on JOB_INT_RAWSTAT (0142, 2 us steps) and sweetmaliahead=64: neither is the limit.
  - So the chain is serial (round 51's finding holds): CA's own part + our encoding (~4 ms) + GPU (8-10 ms), and the
    next commit only after the previous done. Levers: less GPU per heavy frame (the framebuffer re-entries, rtLpw), or
    letting CoreAnimation run a frame ahead (HakiOS's rwm_async exists, off by default: "breakcore" there).
- **HakiOS-MTK after our pin** (origin/ios27 to 11-19, origin/mali-native to 11-22; none of these in fa0e15f): 274cb80
  mip-level attachments; 8795a7f pipeline stages built on a second context (draws don't wait for builds); ddb89cb
  shrink_decided for all stages (NIR memory 2.3 -> 0.47 GB in backboardd); 8804597 invalidate memoryless/DontCare
  attachments (done our way by air35); 2d17f95 attachments not kept are not written back; db32d08/7bd4eb9 held swaps
  (fb_queue) and frame pacing measures; 4a76052 Mali job IRQ on MT6768 (SPI 276 active low, intpol 0x0c53a650; no fps
  change there); c562659/1664898/69c0f73/77b07a2/614cc45 failed fragment chains = a missing sampler in a declared slot.
  Mesa 25.1-25.3 release notes: nothing for Bifrost GL speed.
- **UI width** (keyboard cut at 360 pt): every iOS 16 iPhone is >= 375 pt wide except Display Zoom (320 pt on SE 2/8,
  rendered 640x1136 and scaled), so there is no 360-pt keyboard. Options: (a) 375 pt @2 = 750 px scaled to 720: RSZ0
  cannot (tile_length 736 on MT6768, 0188), a GPU scale pass costs ~1.8 ms at 823 MHz (air26) and +8 % pixels in every
  pass; (b) a 320-pt "Display Zoom" screen: 640x1426 rendered (-21 % pixels), RSZ0 scales up x1.125 (640 <= 736;
  routing from Motorola's mtk_drm_ddp.c in 0188's notes), bigger UI and a little soft; (c) keep 360 pt and scale the
  keyboard inside each app with an injected library: sweetenv matches exact names and the boot line is full, so it
  needs a kernel change (a file instead of the boot-arg, or one name for all apps). Luca's choice later.
- **Zero-copy scanout, facts**: the presenter copies twice a frame with the CPU (out of the surface ~2.4 ms, into the
  panel ~1.6 ms: memmove 4.6 MB each, ~17 % of kernel samples); OVL0 reads physical addresses (no M4U); the 16 MB
  reserve at 0x78200000 holds 3 frames of 720x1604; CoreAnimation draws into 2 surfaces and SwapWait returns at once
  (0190), so direct scanout needs real swap-complete/SwapWait first.
- **Open question for the CPU phase: where CoreAnimation waits.** The display thread idles ~63 % in its run loop, SwapEnd
  and SwapWait return at once (0190), our -commit replays synchronously on CA's thread (~4 ms) and the GPU runs after
  it; yet the next commit comes only after the previous done. HakiOS 8804597 measured on iOS 27 (rwm_early_done=1:
  completed handlers delivered before the GPU is done) the same frame rate: there the window server did not wait for
  completion; their fb_queue=1 (SwapEnd waits for the frame before) held swaps, fb_queue=2 did not. Candidates here:
  (1) completion handlers (test: an early-done abtest phase, risky for buffer reuse, so a phase of its own); (2) CA's
  two surfaces and when the presenter lets one go (copy-out after GPU done); (3) presentation feedback in the vsync
  notification (time, time presented, counter) moving CA's next update. Not built: one question at a time, after the
  glitch is understood.
- Also from HakiOS after our pin: 49da41f (tools/mesa/panfrost-v7-b8csel.patch: Bifrost's b8csel of 16-bit values
  emitted as MUX.v4i8 + SWZ.v4i8, refused by the Mali-G52 r1 = ours, chains ending with status 0x51). Round 58 had 0
  faults in 1281 "256 chains" lines, so not needed now; first thing to try if failed chains ever appear.
- **air39 (giro51 2275adc, log only)**: answers the open question above with numbers. Each frame keeps its
  rwm_command's birth time (made by CoreAnimation) and the air10 lines classify frames in motion (gap < 250 ms) as made
  before the frame before was done, within 4 ms after its done, or later; late frames add "made X ms after the last
  frame's done, recording Y ms (air39)". Reading: mostly "within 4 ms" = CA waits for our done (completion handlers or
  surface release, candidates 1/2); mostly "before" = CA does not wait and the serial chain is our own; mostly "later"
  = CA's own pacing (vsync feedback, candidate 3). drop-air39 = air-ios 50545582833 + drop-metal 50545977091, abtest
  "150 air;0 air;replay 45 10", contains air37 + air38. Next round: payload-metal33 + drop-air39 (in place of
  drop-air38).
- **Coloured squares (round 59), what to read when the logs come**: the 256-chain lines' "N faults, N resets" and
  "MMU fault" lines (GPU errors: clock/voltage or memory); air's import failures "no texture to copy a surface into",
  "no drawable", "no texture to pack a YCbCr surface" and "quarantined" pipelines (a layer drawn without its texture
  would read a stale slot = one flat colour per layer, which fits "everything became squares, wallpaper fine");
  jetsam/memorystatus kills and backboardd changing pid (a respawned window server); the time it started against the
  abtest phases (passtime only in the first 200 s of drop-air36). The disk caches are an unlikely cause: each record
  carries a SHA-1 of its payload and the key holds the dylib's LC_UUID and the boot line, so a torn or stale record is
  not read; a wrong compile would come back on every boot (test: air.args air_pcache=0, then air_cache=0). If it comes
  back: payload-metal33g (823 MHz) first, then drop-air35 (no passtime).
- **0202 (giro51 ede7a64, xnu run 50546685462): the SoC's temperature, read only.** No kernel line said how warm the
  chip gets while the GPU runs at 900 MHz / 800 mV without throttling. therm_setup reads MT6768's thermal controller
  (0x1100b000) only if infracfg's therm/auxadc clocks run and TEMPMONCTL0 shows it still measuring as Linux left it;
  calibration from efuse data1 (0x190, devinfo words 100-117) with the lamu-info atag,devinfo values as fallback
  (cali_en 1, degc_cali 30.0 C, adc_ge 613, adc_oe 481, slope 0); conversion = MediaTek mtk_tc.c
  raw_to_temperature_roomt (raw 0xe10 ~ 37 C, about 1.3 C per 10 counts). Lines "SWEET TEMP: ... (0202)" at bring-up
  and after every 256-chain block (GPU TS_MCU2, A55s TS4-6, A75s TS7-8, hottest GPU so far). Sources in the patch
  header (UP01-Kernel mt6768 mtk_tc.c/tscpu_settings.h/clk-mt6768.c, onn mt6768-thermal.c, lamu-info/live.dts). The
  next kernel = 0201 + 0202: 0201 tries 950 MHz at /2 (boot-arg sweetgpupd2=0 skips it, sweetgpumhz=0 = 823 MHz); while
  the squares are open, make its payload with sweetgpupd2=0 so only the temperature is new.
- 0202 built (xnu run 50546685462 succeeded 22:36 UTC, only the usual declaration-after-statement warnings): xnu-kernel
  61615711 bytes, digest sha256:2cd035e2b6e04aec1c4d40b8eed71ddbff82220734502a80c9d5e492b466b151. Its payload
  (payload-metal34) once Luca downloads the zip: the metal33 boot line with `--unset sweetamp --set
  sweetprof=backboardd.orig --set sweetgpupd2=0` (593 bytes; sweetgpupd2=0 alone does not fit, 616/607).
- Round 60 handed over 20/12 09:10 UTC: payload-metal34-720sb.bin = 0202 kernel (xnu-kernel (11).zip, digest 2cd035e2
  verified; kernel sha256 a00b6282...) into payload-metal33's line with sweetamp unset, sweetprof=backboardd.orig and
  sweetgpupd2=0 (GPU stays at 900 MHz held by FHCTL, 0201 not tried); payload sha256 8a411f45, boot line 593 bytes.
  In /mnt/project-files/giro60/ and Luca's Downloads; drop-air39.zip in Downloads verified (digest eca6b7ec). Read
  "SWEET TEMP ... (0202)", "(air39)", "air37:"/"air38:" lines, and the icons after App Library.

### 2026-12-20 09:20 — round 60: payload-metal34 (0202) reset the phone during the boot; 0203
- Luca 09:10 UTC: "si è riavviato all'improvviso durante il boot" with payload-metal34. The files he sent next
  (log-area59.bin, air+fetch59.txt) are byte-identical to log-area58/air+fetch58: no data on the reset nor on the
  round 59 squares yet.
- Cause (likely, not seen in a log): 0202 read the calibration from the efuse at 0x11c10000 + 0x190. Android never
  reads it there: lamu's nvmem_mtk-devinfo.ko (MediaTek drivers/nvmem/mtk-devinfo.c,
  github.com/MotorolaMobilityLLC/kernel-mtk) only copies /chosen "atag,devinfo" and serves reads from that copy, and
  live.dts maps mipi_rx_ana_csi0a at the same address. A normal-world read there most likely stalled the bus.
- 0203 (giro51 21d40a2, xnu run 50606233540): no efuse read, calibration = lamu-info atag,devinfo words (same values),
  a "reading the controller (0203)" line before the first thermal read, boot-arg sweettemp=0 = off. Meanwhile Luca boots
  payload-metal33 + drop-air39 (works) and pulls a fresh log-area.
- 0203 built (xnu run 50606233540, xnu-kernel digest c5bcc7f6). payload-metal35-720sb.bin = 0203 kernel + metal33 line
  (sweetamp unset, sweetprof=backboardd.orig, sweetgpupd2=0), sha256 e81b4324, in /mnt/project-files/giro60/ and
  Luca's Downloads; handed over 09:45 UTC with drop-air35 (one boot: does 0203 boot, do the squares come with the
  round 58 driver).

### 2026-12-20 09:40 — the coloured squares, round 60 (metal33 + drop-air39, fetch60 + log-area60 + photos)
- Photos 09:14 (phone clock 01:14, boot 01:13): icons, labels and wallpaper fine; every material flat (App Library
  folders, search field pink, widgets, flashlight button), all corners square, lock-screen time missing, Messages
  badge a red square without its number. Photos 09:34 (~20 min after boot): wallpaper gone (flat blue), icons gone,
  labels still drawn, page dots as rectangles.
- Driver: no GPU fault or reset, no refused texture/import, 0 quarantined, caches per build (new dir, 418 records
  of the old build removed). air38 is "on" but the only level != 0 passes (CA's blur pyramid, levels 1-4 of
  448x64/448x96 BGRA8 textures of 9 levels) came in the second window server (pid 291); the first (pid 211), when
  the 09:14 photos were taken, drew none. So air38 is not the cause of the first symptoms; yesterday's squares
  predate air37/38 anyway.
- iOS volume: "hfs: set NearLowDisk ... freeblks 276641 (limit 287744)" at mount (round 58 too: 276364), then
  "set LowDisk: freeblks 261448, warninglimit 262144" ~19 min into the boot (~1 GB free; ~60 MB used per session).
  LowDisk makes iOS purge caches: the 09:34 state (no icons, no wallpaper) and Luca's 19/12 evening "only light blue"
  fit. Next: measure what fills the volume (read-only), then free space with Luca's OK. The flat materials/corners
  in the first minute are not explained yet: metal35 + drop-air35 decides driver vs phone state.
- 09:47 Luca (metal35 + drop-air35): 0203 boots (no reset); the squares are there with the round 58 driver too: first
  the flat materials (as the 09:14 photos), then after SpringBoard restarts (abtest phase) icons and wallpaper gone.
  So not air36-39: the phone's state. Lead: wallpaper-derived materials (folders, dock, widgets, search field,
  lock-screen buttons) use blurred wallpaper snapshots kept on disk; the iOS volume crossed LowDisk (round 59/60),
  iOS purged caches and they are not made again (PosterBoard also asserts at every launch, NOTES 2026-11-15).
- sweetdu (tools/sweetdu/sweetdu.c, giro51 88d33f7): walks the iOS volume at 60 s and 16 min after boot, directories
  >= 8 MB down to depth 5 with growth, /var/tmp/sweetdu.log; built by air-ios (50609077315), run from root.cmd by
  drop-metal when present. drop-air40 = drop-metal 50609416864 (digest 3a8e4989), abtest "150 air;0 air;replay 45 10",
  = drop-air39 + sweetdu. Next boot: metal35 + drop-air40, fetch after ~17 min. payload-metal35t (= metal35 +
  sweettemp=0, sha 99717455) in giro60/ as a spare. Freeing space waits for Luca's OK (AGENTS.md).
- 09:48 Luca: "se c'è da cancellare va bene" = OK to delete files on the iOS volume to free space. Plan: read
  sweetdu's list first, delete only logs, crash reports and caches (sweetroot "rm"/"rm -r" lines in a drop's
  root.cmd), and tell Luca what goes before he installs it.
- 09:55 round 61 (metal35 + drop-air35, air+fetch61 + log-area61, boot 01:42 phone clock): 0203 reads the
  temperature. "SWEET TEMP: thermal clocks on (infracfg CG 0x90 0x90fff800, 0x94 0x82044812)", TEMPMONCTL0
  0x7 0x7 0x3; ~28 C on every sensor at boot; in use GPU (TS_MCU2) max 36.7 C, A55s max 46.4 C, A75s max
  48.4 C (542 lines). Heat is ruled out for the squares. Disk: NearLowDisk at mount (freeblks 273651), LowDisk
  from early in the boot (261932 < 262144), 16 hfs lines, hovering at 261-262k blocks: the volume now stays at
  the "disk full" line for the whole session. No sweetdu section (drop-air40 not installed yet).

### 2026-12-20 10:30 — round 62: the iOS volume is 16 GiB in a 24 GiB partition; growing it (drop-air41)
- fetch62/log-area62 (metal35 + drop-air40, boot 01:52 phone clock, fetched before sweetdu's second walk): volume
  /dev/ufsroot0 1056 MB free of 16384 MB; walk 1 counted 14862 MB in 208025 files / 149515 directories, but listed
  only /Applications (226 MB) and /Library (105 MB) at depth 1: sweetdu took a directory's slot when the directory was
  done (children first), so /Applications' and /Library's subdirectories used all 20000 slots before /System, /private,
  /usr were done. Fixed (c1f5184): slots taken on the way in, 300000 of them, plus the 40 biggest files (>= 32 MB),
  second walk at 10 min. NearLowDisk at mount (272288), LowDisk ~at line 4537 (262038).
- The partition: "SWEET UFS: "ios" on LUN 0: first block 0x343b4f8, 24576 MiB" and "SWEET LOG: console log to the last
  4100 KiB of the partition (block 0x3a3b0f7)" (0x343b4f8 + 6291456 - 1025). The volume (tools/mkiosroot.sh,
  `mkfs.hfsplus -s -J`, 16 GiB) ends at block 4194304: 8 GiB unused before the log ring. Luca chose (card, 10:15)
  to grow it.
- Source read (apple-oss-distributions/hfs 31d5ec2 = hfs-627.100.6, our 0026): HFSIOC_RESIZE_VOLUME = _IOW('h', 2,
  u_int64_t) (core/hfs_fsctl.h); hfs_readwrite.c: root or volume owner, vnode must be the volume root, not read-only;
  hfs_extendfs (core/hfs_resize.c): HFS+ only, journal required (we have one: "jnl: replay_journal" at every mount,
  "/dev/ufsroot0 on / (hfs, local, journaled, noatime)"), DKIOCGETBLOCKSIZE must equal the mount's logical size,
  device bytes >= new size, new size a multiple of logical and physical sizes; then one transaction: bitmap extended
  (ExtendFileC or from the new space), new alternate VH marked, old one freed, headers flushed; journal grown only if
  below 8 MB per 100 GB (24 GiB -> 8 MB, ours ~8 MB). Files do not move. sweet_ufs: DKIOCGETBLOCKCOUNT = partition
  (nblocks * 4096 / 512), writes bounds-checked to the partition. Already today HFS writes an alternate VH 1024 bytes
  before the partition's end (hfs_vfsutils.c: FS smaller than partition keeps two AVHs), i.e. inside the log ring's
  last block; unchanged by growing.
- tools/sweetgrow (21f5a8a): run by root.cmd ("run /usr/local/bin/sweetgrow --grow", drop-metal's new rootcmd
  input), forks, waits 20 s, checks hfs on /dev/ufsroot0, writable, journaled, 4096 blocks, /dev/rufsroot0 512/4096
  and exactly 24576 MiB, volume exactly 16384 MiB (or already the target: nothing to do on later boots), then
  fsctl("/", HFSIOC_RESIZE_VOLUME, 24555 MiB) = 6286080 blocks (+8171 MiB; log ring starts at block 6290431).
  /var/tmp/sweetgrow.log; the kernel prints "hfs_extendfs: will extend" / "extended ... to N blocks".
- 10:35 round 63 (metal35 + drop-air41, air+fetch63 + log-area63, boot 02:28 phone clock): sweetgrow worked.
  sweetgrow.log: before 1003 MB free of 16384 (256911 of 4194304 blocks); partition 50331648 sectors of 512
  (physical 4096) = 24576 MiB; "growing / to 25747783680 bytes"; "grown in 2 s"; after 9173 MB free of 24555 MB
  (2348498 of 6286080). Kernel: "hfs_extendfs: will extend "iOSRoot" by 2091776 blocks", "extended "iOSRoot" to
  6286080 blocks (was 4194304 blocks)", then "hfs: clear NearLowDisk / clear LowDisk ... freeblks:2348587,
  desiredlevel:326144". No hfs/jnl error after it. Journal replay at mount as usual.
- sweetdu (fixed) walk 1: 14895 MB in 208161 files. /System 10363 MB (dyld cache 3176 MB: .symbols 564, .42
  .dyldlinkedit 318, ~20 subcaches of ~110 MB; PrivateFrameworks 2964; LinguisticData 957; Frameworks 710;
  PreinstalledAssetsV2 667), /private/var 3551 MB (db 1326 = diagnostics 1050 [Special 541, Persist 498] + uuidtext
  244; mobile 627 [Library/Caches 87, Logs 49, DuetExpertCenter 174]; staged_system_apps 496; sweet 394 [dropbox.bin
  240, m2v-cache 135]; containers 386; root 160 [coresymbolicationd cache 144]; tmp 134), /usr 615, /Applications
  226. With 9 GB free, no clean-up needed now; candidates later: diagnostics, coresymbolicationd 20H392 cache.
  Next: Luca reboots (same payload, drop stays; sweetgrow then says "nothing to do") and checks materials/icons.
- 10:36 Luca: "è ancora come prima" (likely after the reboot asked for): with 9 GB free the flat materials / square
  corners / missing icons and wallpaper stay. So LowDisk was the trigger, not the ongoing cause. Lead: the LowDisk purge
  (CacheDelete) removed caches that our port cannot make again: PosterBoard's snapshots (PosterBoard asserts at every
  launch, NOTES 2026-11-15/26), the icon cache (iconservices), wallpaper-derived material images. drop-air42 (drop-metal
  50614507730, digest cab5fdc5; same air build as 41, no sweetgrow line) only lists: sweetroot ls of
  /private/var/mobile/Library/Caches, .../Caches/com.apple.PosterBoard, .../Library/SpringBoard; sweetfind (tools/
  sweetfind, installed by pbwrap) "napshot" in mobile/Library + Containers/Data/Application + containers/Shared/
  SystemGroup, "icon" in SystemGroup + mobile/Library/Caches, "poster" in mobile/Library (old baseline:
  sweetfind-posterdata.txt from November). sweetroot cannot take paths with spaces (whitespace tokens).
  Side note: fetch58 vs fetch63 sweetair.log hold the same kinds of lines and the same vertex/fragment function pairs.
- 10:41 fetch64/log-area64 = the plain reboot after the grow (boot 02:35 phone clock): sweetgrow "the volume already
  fills the partition up to the log ring: nothing to do" (9114 MB free), no LowDisk/NearLowDisk in this boot, Luca: the
  squares are still there. No PosterBoard crash this boot; assetsd crash loop (old), tccd SIGBUS once. Outside: iOS 16
  users saw the Home Screen wallpaper go black with low storage (discussions.apple.com/thread/254554048,
  talk.tidbits.com/t/iphone-wallpaper-goes-black-with-ios-16-1-1/20744): wallpaper caches are purgeable there too.
- 10:50 round 65 (drop-air42 listing, air+fetch65): /private/var/mobile/Library/Caches/com.apple.PosterBoard holds only
  an empty com.apple.metalfe (26/11); no poster snapshot anywhere under mobile/Library (sweetfind "napshot": only
  chrono widget snapshots and SplashBoard dirs); PRBPosterExtensionDataStore/59 has the extensions' descriptors
  (gallery) but no "poster"-named file under configurations (the 26/11 backup had one; deeper files are past
  sweetfind's 8 levels, so not proof). lsd IconsCache directory exists. SpringBoard dir: IconState.plist,
  RecentAppLayouts, no cpbitmap.
- Photos compared: 19/12 09:36 (good) default iOS 16 wallpaper, Photos widget with round corners; 20/12 09:14 home and
  lock screen wallpaper also drawn fine (so the wallpaper itself was there at boot), but widget, App Library folders
  and the Messages badge square, badge without its number, lock-screen time missing. So two problems: (1) icons and
  wallpaper lost after SpringBoard's restart = purged caches not made again (PosterBoard snapshots); (2) corner masks,
  vibrant text, badge text = live rendering (CA corner-clip pipelines, label ...Ccl_Icir; vibrancy plus-darker/vcm),
  present at boot and not cache-related; corners were already flaky on 19/12 morning. Asked Luca which parts remain
  now with 9 GB free.
- 10:52 Luca (drop-air42 boot): icons and wallpaper still go after SpringBoard's restart, corners/clock/badges still
  wrong. tools/sweetrecent (326edff, fork 5002808): lists files/dirs on / whose mtime or ctime is in a window (skips
  /private/var/tmp, db/diagnostics, db/uuidtext, vm), oldest first; directories show where entries were removed.
  drop-air44 = drop-metal 50616587314 (air-ios 50616288362, digest 23fe1d21): sweetrecent 19/12 11:00 -> 20/12 09:00
  UTC (1797678000..1797757200) into /var/tmp/sweetrecent44.txt, plus sweetroot cat of com.apple.Accessibility,
  UIKit, springboard and backboardd prefs (mobile). (drop-air43 = same without the fork, not handed out.)

### 2026-12-20 11:30 — round 66 (drop-air44): the breakage began with air35 (round 58); air40 turns it off
- sweetrecent (19/12 11:00 -> 20/12 09:00 UTC): 70 entries, all 19/12 11:00-11:51 UTC (rounds 57-58); nothing from the
  later boots in the window. Not followed further: the shots below answer the question.
- Prefs (sweetroot cat): com.apple.Accessibility.plist has 15 keys incl. EnhancedBackgroundContrastEnabled (Reduce
  Transparency; our metal4b file of 01/12 set it); the values cannot be read from cat's output (one true, one false, two
  integers), but Reduce Transparency would give opaque grey platters, not what the shots show.
- **air's framebuffer shots** (/var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt in every fetch, tools/air/shot2png.py):
  - round 56 (fetch56, drop-air34): all 19 shots whole: round badge with "1", dock material, "Search" pill, lock-screen
    clock, rounded widget, App Library folders blurred and rounded.
  - round 58 (fetch58, drop-air35 = first drop with air35): from the first shots square red badge without number, no
    dock, the pill a flat cyan rectangle, no lock-screen clock; after each abtest phase change (backboardd restart:
    pids 214 -> 295 -> 331) no wallpaper and no icons (flat blue, black, red screens). Exactly Luca's photos of 20/12.
  - round 66 (fetch66, drop-air44): the same (no dock, yellow pill, square badge, flat App Library, no clock).
- So the cause is air35 (HakiosMetalDevice -supportsMemorylessRenderTargets NO): every drop since has it, drop-air35
  too, which is why going back to it did not help. Round 58's "30 % less GPU" was partly work QuartzCore no longer did.
  The disk nearly full was real but unrelated (fixed anyway by sweetgrow). Apple: memoryless = tile memory only, for
  the length of a pass ("Choosing a resource storage mode for Apple GPUs",
  https://developer.apple.com/documentation/metal/choosing-a-resource-storage-mode-for-apple-gpus).
- air40: patch-air.py no longer calls air35_plugin (the method is gone, as up to round 57); README "air40".
  drop-metal: sweetdu no longer at every boot (rootcmd "run /usr/local/bin/sweetdu" when wanted).
- Next: drop-air45 (air40) with payload-metal35, abtest "150 air;0 air;replay 45 10" (phase 2 = after a backboardd
  restart). Check the shots and Luca's eyes; then GPU numbers against round 57 (the scratch's write-back comes back).
- Built: air-ios 50617797651 (ab59749; job log lists air18/19/22/37/38, no air35), drop-metal 50618083588 -> drop-air45
  (sha256:40ac46af..., 12682962 bytes; root.cmd without sweetdu/sweetgrow/sweetrecent). Round 67 = payload-metal35 +
  drop-air45. Comparison picture (shots of rounds 56, 58, 66) in the project files, giro66/confronto-schermate.png.

### 2026-12-20 11:40 — round 67 observed (payload-metal35 + drop-air45, air35 off): everything drawn again; air41
- Luca's photos and air's own shots (fetch67: pids 208 and 303, i.e. before and after the abtest restart of
  backboardd): lock-screen clock, dock material, "Search" pill, round badge, rounded widget, blurred App Library
  folders, wallpaper and icons after the restart. Settings > About: capacity 26 GB, 9.52 GB free. The breakage of
  rounds 58-66 was air35 alone. New daily base: payload-metal35 + drop-air45.
- GPU (kernel slow-chain lines, >1 ms on slot 0, whole boot, so a rough comparison): round 56 (823 MHz, no air35)
  median 2.19 ms, 24 % over 5 ms; round 58/66 (air35) 1.53/1.55 ms, 4-5 %; round 67 1.70 ms, 14 %. The scratch target
  costs again, as expected; less than round 56 (900 MHz now).
- The air10 late-frame lines could not be read: /var/tmp/sweetair.log had reached its 16 MB stop ("log full") some
  rounds ago and the fetch shows its last 1 MB, the same old lines every time (also why fetch58 vs fetch63 looked
  alike). air41 (tools/air/README.md): a new log each boot, the previous one kept as /var/tmp/air-prev.log.
- Built: air-ios 50619058115 (24769bf), drop-metal 50619310260 -> drop-air46 (sha256:e5e1586e..., same driver as
  drop-air45 plus air41). Next boot with it gives a readable sweetair.log (late frames vs round 57).

### 2026-12-20 11:45 — round 68 observed (payload-metal35 + drop-air46): air41 works; smoothness back to round 56/57 level
- sweetair.log now holds this boot only (backboardd 207 = phase 1, 295 = phase 2 after the restart), no "log full".
- Replay windows of phase 1 (air10): 15-20 late of ~270 frames per 10 s (6-7 %), the GPU the cause of 0-1 a window;
  "commit late" (CoreAnimation's CPU side) most of the rest. Round 58 (air35, masks not drawn) 4-5 %, round 56 6.6-7 %.
  The by-hand window at the end: 16 % (22 GPU-caused); phase 2's first window right after the restart 32 %, almost
  all "commit late" (SpringBoard starting again).
- air39: of the frames in motion ~45-55 % are made within 4 ms after the frame before is done, ~30 % later, ~15-20 %
  before: CoreAnimation mostly waits for our previous frame before it starts the next (the serial chain of round 58).

### 2026-12-20 11:55 — round 69: 375 points wide (payload-metal36-750sb), Luca's choice of 10:09
- Why: iOS 16 has no keyboard narrower than 375 pt (except Display Zoom's 320); at 360 pt the keyboard is cut on the
  right and the status bar is Split828 squeezed to 360 (evening research of 19/12, option (a)).
- How, without new code: the kernel already presents any size and scales it to the panel (0138 sweetfb_w/sweetfb_h;
  0156 + SweetMTLDriver airhook: a frame of the presented size gets one GPU pass into a panel-sized shadow, linear
  filter, before its commit). payload-metal36-750sb.bin = payload-metal35-720sb + sweetfb_w=750 sweetfb_h=1670 + ADT
  /arm-io/disp0 canvas 750x1670 (tools/payload-set.py; 159 bytes differ; sha256 e3c59764...). 375x835 pt @2, the same
  shape as the panel (720/750 = 0.96, 1604/1670 = 0.9605: circles stay round); 375x812 (the iPhone X's points) would
  stretch the UI 2.9 % in height, as the 828x1792 era did. The status bar stays Split828 forced by sweetsbar (scaled
  to referenceWidth 375); Split58 (the iPhone X's) is the next thing to try if it looks wrong.
- Cost expected: the shadow pass, ~1.8 ms at 823 MHz (air26), plus 8.7 % more pixels in every pass. Driver stays
  drop-air46 (no new drop). Fallback: payload-metal35-720sb.bin. payload-u (750x1624 with crop, 26/11, GL era) showed
  a black lock screen once; not seen since the poster fixes, to watch.
- Read: keyboard whole (Spotlight), status bar, lock clock/wallpaper, "SWEET FB: ... presented as 750x1670 (scaled",
  the 720x1604 shadow passes in air's chain tags, air10 late frames against round 68, the shots (750x1670 now).

### 2026-12-20 14:10 — air42: step 2, CoreAnimation's memoryless scratch target not written back (giro51 23cc904)
- Goal (Luca's order of 11:38, step 2): air35's GPU saving without air35's breakage. QuartzCore's second full-screen
  colour attachment (fmt 80 BGRA8, load DontCare, store Store on air; air18 logs) is written back to RAM at the end of
  every pass (~4.6 MB each, ~1.5 ms). On Apple GPUs it is memoryless and never leaves tile memory.
- Sources read: Apple, "Choosing a resource storage mode for Apple GPUs" (memoryless = contents live only for the
  pass); HakiOS-MTK 8804597 (discard of memoryless/DontCare attachments via pipe->invalidate_resource at the pass
  switch + panfrost-v7-invalidate.patch) and c562659 (turned off: Mali failed fragment chains 0x58/0x5b); Mesa 25.0.7
  panfrost pan_job.c (discard = !(batch->resolve & mask), preload rule), pan_resource.c (invalidate works on the batch
  of the bound framebuffer), pan_desc.c (discarded RT: internal format forced R8G8B8A8, no write_enable).
- Why HakiOS failed (my reading): rwa_render_draw ends every draw by binding the empty framebuffer, so their
  invalidate at the switch reached an empty batch or a clear-only pass left bound, never the pass they meant, and could
  leave a batch writing nothing back; their iOS 27 targets were also RGBA16F/R32F, which the forced R8G8B8A8 tile
  format does not fit.
- air42: the plug-in flags textures made with storageMode 3 (Memoryless) (log "air42: texture WxH fmt F asked
  memoryless"); panfrost decides at submission on the batch itself: a flagged, drawn, 8888 single-sample colour target
  is not written back and its valid bit is cleared, only if another target of the batch is still written. While on,
  the texture says storage mode 3 (so CoreAnimation does not reuse it as a normal texture). No invalidate_resource.
- Off by default: air.args air_discard=1 or abtest token "discard". Next drop: drop-air47, abtest
  "150 air+discard;0 air;replay 45 10" (phase 1 with, phase 2 without). Read: "air42:" lines (targets unwritten per
  phase), any Mali fault/"failed" chain in log-area, air18 store column (0 = DontCare in phase 1), GPU time of heavy
  frames per phase, and above all the framebuffer shots of phase 1 against phase 2 (masks, dock, clock, badges).
- Built: air-ios 50634967313 (23cc904; job log: "patch-air mesa: air42 in", "patch-air plugin: air42 in") ->
  drop-air47 = drop-metal 50635291735 (artifact sha256 ca49d548...), abtest "150 air+discard;0 air;replay 45 10",
  allow AegirPoster. Use with payload-metal36-750sb (round 69 not reported yet: phase 2 is then the 375 pt control,
  phase 1 against phase 2 is air42 alone) or payload-metal35-720sb.

### 2026-12-20 14:50 — air43: step 3 (CoreAnimation and the CPU), giro51 69f0c3b
- Found in log-area68 (kernel 0194 "SWEET WAIT"): the kept 16 MB thread that runs CoreAnimation's Metal work
  (sweet-air-display, bound to core 6 with the display thread by 0170) runs at **priority 37**, the display thread at
  54. Its user-interactive QoS is clamped to user-initiated in a daemon. Behind SpringBoard (pid 208, 46/47) and apps
  (46/47) on core 6 it waited 40-130 ms every 10 s, single waits up to 47 ms; in the backboardd after the restart
  (pid 295) ~1 s every 10 s, longest 204 ms, 34 waits over 4 ms: the 32 % late frames of that phase. The display
  thread waits for it the whole time, so CoreAnimation's frame ran at 37.
- The CPU "boost for animations" of the plan is not needed: A75s at 1999 MHz (0193) and A55s at 1699 MHz (their top
  on this phone, round 48) the whole time, no DVFS under XNU. The lever is scheduling.
- air43: (1) sweet_air_worker.cpp: that thread takes the display thread's policy and priority (pthread_getschedparam
  on the caller, pthread_setschedparam in the thread), log "air43: the display thread's kept thread at its
  scheduling ..."; air.args air_inherit=0 / token "noinherit" = as before. (2) plug-in: CoreAnimation's own
  -waitUntilCompleted / -waitUntilScheduled counted every 10 s ("air43: waits by the caller"). (3) token "earlydone":
  completed handlers at submission (HakiOS 8804597 rwm_early_done=1, a measurement): does the window server wait for
  completion (air39: ~half of frames made within 4 ms after the previous done)? Resources stay held to the real fence.
- Built: air-ios 50637900643 -> drop-air48 = drop-metal 50638272998 (sha256 b4c61cfc...), abtest
  "150 air+noinherit;150 air;0 air+earlydone;replay 45 10": phase 1 as before (boot), phase 2 with air43 (after a
  backboardd restart, the case that was worst), phase 3 air43 + earlydone. Contains air42 (off). After drop-air47.
- Read: SWEET WAIT "its priority" of the kept thread per phase (37 -> 54) and its runnable ms; air10 late frames per
  phase; air39 split in phase 3; "air43: waits by the caller"; shots of phase 3 for wrong frames.

### 2026-12-20 15:10 — round 69 result (payload-metal36-750sb + drop-air46, air+fetch69 / log-area69)
- Luca: everything normal at 375 pt (keyboard whole). Kernel: "presented as 750x1670 (scaled, 326 ppi)", swaps of
  750x1670 surfaces, "frames come scaled by the GPU (surface 5 for 3), copied one to one", GPU-scaled 241-337 frames
  per 10 s. Shots (3, backboardd pid 55, 750x1670): lock clock, dock material, Search pill, badge all drawn. The home
  shot with a flat blue band and no status bar items is a transient also seen in round 68 (207-5).
- Cost: presenter's GPU wait 3.3-6.3 ms average per 10 s (round 68: 2.0-3.6): the shadow pass + 8.7 % more pixels.
  Copy into the panel 2.7-3.3 ms in one step (round 68: 2.4 out + 1.5 in). 0190 (copy out at GPU done, frames whose
  surface is drawn again not shown) is off when presented scaled: a later kernel patch can extend it to the shadows.
- Fetch taken ~1 min after the UI: only 4 air10 windows (21 % warm-up, 16, 13 % with 24 GPU-caused, 7 %), too few to
  compare with round 68. Kept display thread (pid 55 thread 2313) runnable 60-427 ms every 10 s, more than in round
  68: air43 (drop-air48) aims at exactly that. Daily base now payload-metal36-750sb.

### 2026-12-20 15:25 — round 70 result: air42 works but saves nothing measurable (drop-air47, air+fetch70 / log-area70)
- Phases as planned: pid 206 "1-air+discard" (air42 on), pid 302 "2-air" (off). CoreAnimation asks memoryless for its
  750x1670 scratch (and 776x24, 555x290, 128x64), all BGRA8 1 sample. Phase 1: ~2,600 batches per 10 s left their
  memoryless target unwritten, 0 needed the "keep one" rule; phase 2 wrote back the same ~2,700 per 10 s.
- Safe: 0 faults and 0 resets in all 942 "256 chains" lines; shots of phase 1 (6) as whole as phase 2 (5): lock
  clock, dock material, Search pill, badge, widget. The black Photos widget in 206-0 is the start of the Photos app
  launch zoom (206-1), not a missing material.
- No gain: GPU per 256 chains median 136 ms (phase 1) vs 128 ms (phase 2); kernel slow chains median 1.68 vs 1.71 ms,
  >5 ms 22 vs 20 %; replay windows late 6/11/10/6 % vs 6/6/7/9 %. Why: the scratch target is AFBC (chain tags "Acw":
  AFBC, cleared, written) and mostly the clear colour, so its compressed write-back is small. air35's 30 % in round
  58 was CoreAnimation not drawing masks/backdrops (air40), not this write-back. air42 stays in the tree, off by
  default (air_discard=1 / token "discard").
- Where the GPU time is: the chain sample (phase 2, 9 s) has 1296 "rtLpw,Acw" + 448 "rtLpw" passes = the LINEAR
  IOSurface framebuffer preloaded and written back whole at every pass into it (memory: ~1.5 ms each). That is the next
  GPU lever (AFBC or tiled framebuffer with the presenter reading it, or fewer re-entries), a bigger job for later.

### 2026-12-20 15:40 — round 72 result: air43 works, late frames unchanged; CPU side is no longer the limit (drop-air48)
- Files air+fetch72 / log-area72 (round 71 was a reset in early kernel boot, the retry booted). Phases as planned:
  pid 212 "1-air+noinherit", pid 291 "2-air" (air43), pid 328 "3-air+earlydone". 0 faults, 0 resets (645 "256
  chains" lines). Note: log-area72's tail after pid 328 (pid 329, kept thread at 37) is an older boot left in the ring.
- air43 log: "the display thread's kept thread at its scheduling: policy 4 priority 54 asked, set (now policy 4
  priority 54)" in phases 2 and 3; phase 1 "at its QoS alone, as before".
- Kernel 0194 SWEET WAIT, per 10 s in motion: phase 1 kept thread (priority 37) runnable 66-109 ms, longest 4.5-7.7 ms,
  2-9 waits over 1 ms; CA display thread 12-18 ms. Phase 2 kept thread (54) 10-16 ms, longest 0.5-1.4 ms; but the CA
  display thread now 31-89 ms, longest 3.4-5.2 ms, waiting behind our thread (both priority 54, both bound to core 6).
  Together ~115 -> ~70 ms per 10 s: less than 1 % of the time either way.
- air10: phase 1 1453 frames, 7.8 % late (commit 58, encoding 12, GPU 36, rest 8); phase 2 1281 frames, 7.6 % (44, 8,
  38, 7). No change. The "commit came late" frames are made a median 10-12 ms after our previous frame's done, with
  ~2 ms of recording: CoreAnimation is not short of CPU there, it starts late for another reason (its next tick, the
  client's commit, or a natural pause at the start of a motion, which this counter also counts).
- No "air43: waits by the caller" line at all: CoreAnimation never calls waitUntilCompleted/waitUntilScheduled.
- earlydone (phase 3): windows 1-5 like phase 2 (~35 % of frames still made within 4 ms after the real done, so CA also
  waits on something tied to the real GPU done, not only the completed handlers); the last window ran ahead (403
  frames, 336 made before the previous was done) and the GPU became the limit: 40 % late, 138 GPU-caused. One shot of
  phase 3 (328-4) is broken (black with torn rows), as expected from early completion. Measurement only, stays off.
- Shots: phase 1 (5) and phase 2 (5) whole. Shot 0 of phases 2 and 3 (surface 53/129, not a framebuffer, 4138 bytes) is
  the Unity poster (red/green/black, "Tuesday, January 9 09:41"): PosterBoard's preview drawn at the restart, correct.
- Kept: air43 on by default (fewer and shorter waits, nothing worse); air42 and earlydone off. drop-air49 = the same
  driver (air-ios 50637900643) with the daily abtest "150 air;0 air;replay 45 10" (drop-air48 stays in earlydone after
  300 s, so not for daily use).
- What is left of the stutter: about a third GPU-heavy frames (openings: 8-16 passes, LINEAR framebuffer passes
  "rtLpw"), the rest CA starting late. Source for the comparison: HakiOS-MTK 7bd4eb9 ("80-85 % of the gaps in motion on
  time; the late ones GPU-bound in openings, CoreAnimation starting late otherwise") and db32d08 (swaps held in
  SwapEnd for a place in the display queue keep CA's render thread from its next tick; ours returns at once, 0190).

### 2026-12-20 16:00 — air44: the window server's frame in AFBC (giro51 0dafdc4), drop-air50
- Luca's choice (decision card, 15:39): the GPU in the openings first, then hardware.
- Why: the heavy frames go back into CoreAnimation's 750x1670 frame ~5 times (blur reads, drawing goes on); each pass
  into it preloads and writes back the whole LINEAR frame (`rtLpw`, ~5 MB in + ~5 MB out, ~1.5 ms). At 375 pt only the
  GPU reads that memory (airhook's shadow pass; kernel 0156 always uses the shadow once a surface has one).
- air44 (patch-air.py air44_mesa, tools/air/README.md): a presented-size BGRA8 surface texture sampled by the shadow
  pass is moved at its next draw into AFBC (16x16, sparse, tiled headers + solid colour, like CA's scratch "Acw") with
  panfrost's pan_resource_modifier_convert; every texture over the same surface shares the moved resource. Worker:
  no invalidation of the moved surface's old memory; shots of the shadow as sweetair-shot-...-<100+n> (SweetMTLDriver's
  own shots of such a process stay at the frame before the move). Off unless air_fbafbc=1 / token fbafbc.
- Sources: Arm AFBC page ("up to 50 %" bandwidth), Arm Vulkan best-practice AFBC sample (write bandwidth 788 -> 529
  MiB/s, -33 %), Mesa commit "panfrost: add resource modifier conversion" (mesa-commit list, January 2021).
- Built: air-ios 50646439715 (0dafdc4, patch log "air44 in"), drop-metal 50646762865 -> drop-air50, abtest "150 air;150
  air+fbafbc;0 air;replay 45 10" (phase 2 = air44 after a restart, phase 3 = off after a restart: the clean A/B).
- Read: "air44:" lines (surface marked, "now drawn in memory of the GPU's own", ms of the copy, others moved), chain tags
  rtApw instead of rtLpw for 750x1670 passes, GPU per 256 chains and slow chains phase 2 vs 3, air10 late frames (GPU
  part), Mali faults/resets, shots 100+ of phase 2 (whole? same as phase 3's).

### 2026-12-20 16:20 — round 73 result (drop-air50, air44): works, no clear gain; air44 stays off
- Files air+fetch73 / log-area73. Phases: pid 209 "1-air", pid 293 "2-air+fbafbc", pid 331 "3-air" (fetch ~20 s into
  phase 3, too short to compare: phase 2 against phase 1's replay windows). log-area73's tail (pids 328/329) is round 72.
- air44 did what it should: surfaces 93 and 94 (750x1670 BGRA8) marked by the shadow pass and moved at their next draw,
  3.0-3.1 ms each, AFBC modifier 0x800000000000351 (16x16, sparse, YTR, tiled headers + solid colour), 5460 KB; later
  textures over them got the moved frame. Last phase-2 chain tagged 750x1670 "rtApw,Acw" (was rtLpw). 0 faults, 0
  resets. SweetMTLDriver's shots of pid 293 all show the frame at the move (restart spinner): the old memory is no
  longer written, as expected. The worker's shadow shots did not fire (display surfaces are not in the record's
  invalidated list): fixed in 28be751 (record keeps the display targets apart).
- Measures, phase 1 vs phase 2: GPU per 256 chains median 137 -> 129 ms (p75 150 -> 142, p90 212 -> 200); presenter GPU
  wait ~4.5 -> ~4.0 ms; but in the replay windows (40-110 s) the fragment chains over 1 ms add up to ~300 -> ~330 ms
  per 10 s (>5 ms 23 -> 30 per 10 s, median 1.7 -> 1.9 ms). air10 late frames 5/8/7/9/5 % vs 7/7/6/8/5 % (first window
  after the restart 30 %, 54 GPU-caused: 7-pass frames of 43-128 ms right after the restart, queue included).
- Reading: the framebuffer passes are not limited by memory traffic (air42 and air44 both cut traffic, neither moved
  the late frames). The heavy frames' GPU time is shading (blur/material passes, 12-16 passes, ~100 draws) plus the
  fixed 720x1604 shadow pass of 375 pt (air26, round 34: ~1.8 ms a frame). Daily drop back to drop-air49.
- Zero-code test proposed to Luca: Settings > Accessibility > Display & Text Size > Reduce Transparency (iOS replaces
  the blurred materials with solid ones): if the openings get smooth, the blurs are the GPU cost to work on.

### 2026-12-20 16:40 — blurs: air45 (shader cost per unit) + air46 (half varyings at 16 bits), drop-air51
- Luca 16:12: with Reduce Transparency the stutters are fewer, so the blurs are the cost; "finiamo la GPU" (GPU first,
  to the end). Luca 16:09: "uso di tutti i giorni" only once GPU, CPU and the rest are stable: say "ultima versione
  buona" (payload-metal36-750sb + drop-air49) for the best test combination.
- Round 73 read again: heavy frames (13+ passes) GPU ~14 ms median, encoding ~4 ms; kernel 0178 "slot 0 132, slot 1 6"
  of 138 ms, both slots never at once: the GPU is busy shading (fragment), geometry ~5 %. Blur pipelines seen (air21):
  downsample_4/8_frag_lph (from the 750x1670 frame to 190x420), narrow_blur_7..27_frag_lph (190x420, 128x64, 64x64,
  100x215), single_pass_blur_3_lph, all with downsample_blur_vert_lph; every CoreAnimation pipeline here has 2 colour
  targets and blends reading the target. Presenter copy at 375 pt ~3.3 ms of CPU 7 a frame; a CPU scale in the kernel
  took 13.6 ms (0156's note), so the shadow pass stays on the GPU for now.
- Found (HakiOS air_to_nir.c make_io_var): every 16-bit varying is widened to 32 bits on both sides, their 24 October
  fix, still needed on the vertex side (bifrost_compile.c bi_emit_store_vary asserts 32-bit stores on v7) and for flat
  loads (bi_emit_load_vary: 32-bit only). The fragment side can read interpolated ones at 16 bits the way Panfrost
  reads a GLES mediump varying. Arm's counter guide: "32-bit interpolation is half the performance of 16-bit".
- **air46** (e7e4215): the fragment shader's interpolated half inputs marked GLSL_PRECISION_MEDIUM -> F16 in memory
  (pan_collect_varyings.c), vertex stage still 32-bit through the descriptor's conversion, read at 16 bits by
  nir_lower_mediump_io except flat inputs and texture coordinates (bi_fp32_varying_mask). Token "fp16vary" /
  air.args air_fp16vary=1; the air32 translation key carries the switch. **air45**: "air45:" line per fragment variant
  with Mesa's shader-db statistics (arith/texture/vary/ldst cycles, registers, threads) and the Metal function's name.
  Details and sources: tools/air/README.md "air45 and air46". Patches applied clean to a local tree first.
- Built: air-ios 50650490541 (e7e4215, patch log "air45 in", "air46 in", no new warnings), drop-metal 50650824751 ->
  drop-air51, abtest "150 air;150 air+fp16vary;150 air+passtime;0 air;replay 45 10" (phase 1 baseline + all air45
  lines, phase 2 air46, phase 3 air26 pass timer without air46, phase 4 baseline). Boot with payload-metal36-750sb;
  fetch + log-area after ~9 min (phase 4 running), with Reduce Transparency OFF.
- Read: "air46:" lines (on in phase 2 only, which inputs), air45 lines of phase 1 vs phase 2 (vary cycles of the same
  functions), shots of phase 2's process against phase 1's (must look the same), air10 late frames and GPU per 256
  chains phase 2 vs phase 1 (replay windows), faults/resets, air26 table of phase 3 (cost by kind of pass: blur passes
  vs 750x1670 passes vs the 720x1604 shadow).

### 2026-12-20 17:05 — round 74 result (drop-air51): air46 safe but no gain; where the GPU time goes
- Files air+fetch74 / log-area74. Phases: pid 207 "1-air", pid 293 "2-air+fp16vary", pid 327 "3-air+passtime"
  (crashed after ~20 s, see below) and pid 349 (launchd's restart, still phase 3). Fetch taken in phase 3.
- air46: on in phase 2 only; it marked fixed_frag_lph_cph, home_affordance_base_lph and luma_boost_lph's `color`
  (half4) mediump. Shots of pid 293 look like pid 207's (home, widget page blur, lock screen, dock, badges). No gain:
  heavy frames (13+ passes) GPU median 13.8 -> 13.3 ms, p75 15.4 -> 15.2, replay windows 5-8 % late in both. air45
  explains it: these varyings are preloaded on v7 (fixed_frag "4/8/12 preloads", vary 0.00 cycles), not the limit.
  air46 stays off.
- air45 (shader-db, normalised cycles): fixed_frag_lph_cph (117 variants) arithmetic-bound, median 0.92 arith / 0.50
  texture, range 0.08-5.6; blurs texture-bound and small: narrow_blur_N (N+1)/4 texture cycles (23 -> 6.0), downsample_4
  2.0, downsample_8 8.0, single_pass_blur_3 2.0, variable_blur_frag_lph 8.0 arith; all 32 registers, 2 threads, no
  spills.
- air26 (phase 3, 9 windows, ~2100 frames, times include each pass's flush + wait): per frame ~12.4 ms; the main
  750x1670 pass (first pipeline PBGRAXm_A2Xhf, ~36 draws) 5.76 ms = 46 %; material passes
  PBGRABsovXm_TmuaA2Xhfn_IsrcCcl_Isup 2.37 ms x0.69 = 13 %; the 720x1604 shadow scale 1.41 ms = 11 %; image passes
  (Timg..Ccl) 2.5 ms each ~10 %; blur downsample 190x420 0.94 ms x0.55 = 4 %; small blur targets (64x64, 128x64)
  ~0.2 ms each (pass floor). A one-draw full-screen pass costs ~1.4 ms, each more full-screen layer in a pass ~1.1 ms,
  which matches fixed_frag's arithmetic (0.92 normalised, x24/16 for G52 2EE: ~1.4 cycles a pixel, 1.25 Mpixel / 2
  cores / 900 MHz ~ 1.0 ms). So the blurs' own shaders are cheap; the frame's cost is CoreAnimation's full-screen
  layers, shaded by an arithmetic-bound layer shader, plus the fixed shadow scale.
- Crash: backboardd pid 327 SIGSEGV in system code (pc 0x1fb759e70, far 0x106080030 = 0x30 past a 32 KB region of
  VM tag 51 = LAYERKIT, CoreAnimation's own memory) ~20 s into the passtime phase. First backboardd crash in
  log-area48..74. Only seen with air26's per-pass waits; passtime is a measuring mode, never in a daily drop.
- Next: look inside the layer shader (NIR after Panfrost's passes + Bifrost disassembly of the variants the costly
  pipelines use) to cut its arithmetic; after that, the 720x1604 shadow (MDP hardware scaler) as the other lever.

### 2026-12-20 18:00 — air47: dump the layer shader's code (drop-air52, read only)
- Goal: cut the arithmetic of fixed_frag_lph_cph, the layer shader behind ~46 % of a heavy frame (round 74). First read
  what our AIR->NIR translation leaves after Panfrost's and Bifrost's passes, and which variants the costly pipelines
  use.
- air47 (tools/air/README.md): "air47: LABEL uses bin H" lines (pipeline label -> fragment variant, H = air45's bin
  hash); with token "shaderdump" each compiled fragment variant's NIR + Bifrost disassembly goes to
  /var/tmp/sweetair-dump-PID-N.txt (4 x ~950 KB max). Same output as Mesa's BIFROST_MESA_DEBUG=shaders
  (bifrost_compile.c BIFROST_DBG_SHADERS -> nir_print_shader + disassemble_bifrost), to a file.
- Read next: hot labels from round 74's air26 table -> their bins -> the variants' disassembly; look for conversions
  (f16<->f32 widening of air's half values), redundant clamps/multiplies by constants and work that function constants
  should have folded away.
- Built: air-ios 50653699696 (bda6d64, no new warnings), drop-air52 = drop-metal 50654164717 (artifact sha256
  525875ad...), abtest "150 air+shaderdump;0 air;replay 45 10". Boot with payload-metal36-750sb, Reduce Transparency
  OFF, fetch + log-area after ~5 min. Read: sweetair-dump-* files (phase 1 pid), "air47:" lines.

### 2026-12-20 19:20 — round 75 result (drop-air52, air47): the layer shader is already tight
- Files air+fetch75 / log-area75. pid 209 "1-air+shaderdump" (crashed at ~3.6 min, see below), pid 281 (restart,
  still phase 1), pid 330 "2-air". Dumps: sweetair-dump-209-0/1 (134 fragment variants), -281-0 (5).
- air47 labels -> variants (pid 330, 148 lines). The hot pipelines of round 74's air26 table:
  PBGRAXm_A2Xhf / PBGRABsovXm_A2Xhf -> bin 88ce9ba8: 4 instructions (2x V2F32_TO_V2F16 of the preloaded colour, ATEST,
  BLEND), 0.08 cycles. PBGRABsovXm_TimgA2Xhf_Isrc -> 1a6136b4 and _Ialp -> e425aeed: 14 instructions, texture-bound
  (0.5); the arithmetic is Metal's bias guard (bias from a uniform, NaN/inf -> 0, clamp, to fixed point) feeding TEXC.
  Materials Tmua..Isqr 97aee8f0 1.13, Tmua..Isup 849efd6f 1.54, Tmuan..IsrcCcl_Isup c8e3a271 2.25 (continuous-corner
  mask polynomial in f32 + colour matrix in f16, as Apple's source). No widening waste worth a change.
- air19: every hot pipeline blends (reads dest 0x1) into 2 colour buffers (frame + CA's scratch, format 54 both), so
  forward pixel kill cannot apply; 0 blend shaders (fixed-function blending).
- So the main pass is pixel-bound: Bifrost aims at one 32-bit pixel written per core per clock (Arm, "The Mali GPU: an
  abstract machine, part 4"): 2 cores x 900 MHz = 1.8 Gpixel/s, a 750x1670 full-screen layer >= 0.7 ms; measured
  ~1.1 ms (shadow pass 1.65 ms incl. wait for 1.16 Mpixel). Near the hardware limit; Reduce Transparency helps because
  it removes layers and passes.
- Crash: backboardd pid 209 SIGSEGV, pc 0x1e28e1e70 lr 0x1b4763ffc, far 0x11c630030 = 0x30 past a 16 KB IOKit (tag 21)
  region. Round 74's crash (pc 0x1fb759e70, lr 0x1cd5dbffc) has the SAME stack: every address differs by 0x18e78000
  = the difference of the two boots' shared-cache slides (0x29c58000 vs 0x10de0000). Unslid pc 0x1d1b01e70,
  lr 0x1a3983ffc. Seen only in measuring phases (passtime, shaderdump: both slow the driver), never with drop-air49.
- Next: Luca chooses (card) between the remaining visual defects, the 750->720 scale on the display hardware, or
  moving on to CPU/hardware.

### 2026-12-20 20:00 — Luca: "Difetti visivi rimasti"; air48 + air49 + air50, drop-air53
- Decision card (19:13 UTC): GPU performance is near the chip's limit, so the GPU phase ends with the visual defects
  (square corners in animations, double battery bolt, grainy icons, black app-switcher previews), not the 750->720
  hardware scaler nor moving on.
- Round 75 evidence: the double bolt is still in the shots (green battery, white bolt inside, a second white bolt over
  the tip); the wallpaper gallery shot (330-6) shows empty poster tiles while the log refuses a 750x1670 A8 surface.
- air48 = A8 surfaces copied in; air49 = full-size status bar crops; air50 = draw log around destination-out draws
  (tools/air/README.md). Next round reads: air49 crops (shot2png), air50 lines, whether "no drawable: pixel format 1"
  is gone and the wallpaper gallery tiles show.

### 2026-12-21 09:20 — Luca: GPU and CPU done properly first; partial passes already cheap
- Luca (21/12 09:05): never propose moving past GPU/CPU; move to the CPU only once the GPU is stable and finished. His
  target (20/12): 60 fps, no lag, "impeccabile".
- Checked the lever proposed on 20/12 evening (restrict each pass to the area it draws): Panfrost already does it.
  G52 r1 tilebuffer 16384 (pan_props.c) -> budget 8192 B; CA's two BGRA8 targets = 8 B/px -> tile 1024 clamped to
  16x16 (pan_select_tile_size), equal to the AFBC block, so pan_force_clean_write is false; CRC off -> the preload
  frame shader runs in INTERSECT mode (pan_fb_preload.c), i.e. only on tiles with geometry, and clean_pixel_write is
  set only for cleared targets (pan_prepare_rt). A pass that draws the dock costs the dock's tiles, not the frame.
- The hot CA pipelines all blend One/OneMinusSrcAlpha (air19 "reads dest 0x1", pan_blend_reads_dest), including the
  plain PBGRAXm_A2Xhf, so forward pixel kill never applies: hidden pixels under (actually opaque) layers are shaded.
- Remaining GPU levers with an identical picture: zero-copy scanout (the shadow pass draws into the 16 MB panel
  reservation at 0x78200000, triple-buffered, OVL0 L0 ADDR switched at the swap; OVL0's larb port reads physical
  addresses; drops the 3.3 ms CPU copy and ~9 MB of memory traffic a frame), the 750->720 scale off the GPU (RSZ0
  limited to 736-wide input, 0188; MDP memory-to-memory needs its larb ports off the M4U or an M4U table), an overdraw
  measure, 950 MHz (0201).

### 2026-12-21 14:40 — round 76 result (drop-air53): the bolt's knock-out is drawn right
- Files air+fetch76 / log-area76. pid 212 "1-air", pid 296 "2-air". No backboardd crash (the crash of rounds 74/75
  only came with measuring phases).
- air49 crops (9, 750x100 full size): the double bolt only in the first one (212-200, 10 s after the first frame);
  the 8 others show one bolt inside the battery with its knock-out outline, as on an iPhone. So the destination-out
  path (scratch target 1 + fbfetch composite) works.
- air50 (8 dumps): QuartzCore's status bar sequence in one pass: TatcA2S1 (clear target 1, colormask 0 on target 0),
  TcmaA2S1Lln source-over shapes into target 1, A2S1 replace + TcimA2S1_Isup over the battery box (scissor e.g.
  621,32-675,54), TcmaA2S1Lln, Bdot TcmaA2S1Lln (zero / one-minus-src-alpha) the knock-out, TcmaA2S1Lln the bolt,
  then TcimA2Xhf_IsrcM1 composites target 1 onto the frame (fs reads 0x2). Blend factors as Gallium values
  (1 ONE, 17 ZERO, 19 INV_SRC_ALPHA). Across the dumps the battery box moves right 621 -> 642 and the knock-out grows
  582 -> 750 vertices: an animation at start (status bar layout / charging indicator), which the first crop caught.
- air48 not exercised: no 'A008' surface asked this boot (wallpaper gallery not opened?). Asked Luca.
- air10 replay windows 5-10 % late (commit late and GPU about even), as before.
- Next: zero-copy scanout (shadow pass straight into the panel reservation).

### 2026-12-22 10:30 — 0204 + air5: zero-copy scanout written (not built yet)
- Why: round 76's presenter line, "copy 2611-2877 us average" per frame (A75, 4.6 MB read + 4.6 MB written while the
  GPU wants the same DRAM), and "scan wait 8.7-13.5 ms average" (the copy waits for the frame done, then races the scan).
- Facts checked for lamu: XNU's RAM starts at 0x140000000 (payload-metal36 header phys_base 0x140000000, mem_size
  0xffe00000), so no kernel allocation is below 4 GB, and OVL0 addresses 32 bits only (Motorola's
  kernel-kernel_device_modules-6.6, android-15-release-vvta35, mediatek_v2/mtk_disp_ovl.c mt6768_ovl_driver_data:
  is_support_34bits false, support_shadow false). The reservation: lamu-info live.dts mblock-15-framebuffer
  <0x78200000 0x1000000>, dmesg "nomap non-reusable"; three frames of round_page(2880 x 1604) = 0x468000 fit.
- When to write L0 ADDR: MT6768's OVL has no shadow registers; Android's mtk_drm_crtc.c (same tree) writes a frame's
  configuration after the output's end-of-frame event (mtk_crtc_wait_frame_done before the config), i.e. in the
  blanking. Linux upstream did the same for SoCs without shadow registers (mtk_crtc_ddp_irq -> mtk_crtc_ddp_config;
  LKML "drm/mediatek: add shadow register support", 2016: "so we don't need to write registers in the blanking
  period"). Here: right after waitScanout sees the frame done. OVL INTSTA bit 14 = START (mtk_disp_ovl.c
  INTEN_FLD_START_INTEN) tells when the next frame has begun, i.e. when the frame left is no longer read.
- **0204** (xnu/patches/0204-mt6768-fb-zero-copy-scanout.patch): sweet_mali.c keeps the three frames (surface 1 = the
  panel memory, two physical surfaces made by SweetFramebuffer at +0x468000 / +0x8d0000), hands one out per shadow
  (sysctl sweetmali.fbscanout), never one shown, still read, or a fresh shadow; marks 4 pixels at hand-out (still
  marked at the swap = the GPU did not draw: not shown; 3 times = off). SweetFramebuffer switches OVL0 L0 to the
  shadow's frame after the frame done, frees the old frame at the next START (or a refresh later); fPixels follows the
  frame shown so every CPU path still draws where the panel reads. Boot-args: sweetfb_flip=0 off, sweetfb_flipsof=0
  no START watch. Lines: "SWEET FB: scanout (0204)" at start and every 10 s.
- **air5** (tools/metal2/SweetMTLDriver.mm, airhook draw_shadow): asks the kernel for a frame for each shadow; the
  texture over the frame's surface is used only if the air driver draws it in place (rwm_texture_in_place == the
  frame), else off for good; none free = its own shadow, copied as before. abtest token "noflip" (or
  /var/sweet/noflip) = off for that phase. Lines "air5:" in sweetmtl2.log.
- Host check: the sweet_mali.c part compiled with clang (-Wall -Wextra -Wshadow -Wshorten-64-to-32) against stubs and
  its bookkeeping simulated (rotation over 3 frames with 2 alternating CA surfaces, 2 frames in flight, third refused,
  swap without a new draw, undrawn marks). The rest is compiled by CI.
- Risks: the GPU import of the physical surface (IMPORT_HOST over a device mapping; the 0189 notes saw air draw into
  surface 1 at 720) and EMI protection of the reservation for the GPU; both are caught (not drawn in place -> air5
  off; marks left -> 0204 off) and the drop A/Bs it with "noflip".
- Read next round: "SWEET FB: scanout (0204)" (switched vs CPU copies, late, next start us, none free), the 0141 line
  ("copy" should fall to ~0 in the flip phase, scan wait unchanged), "air5:" lines (drawn in place?), air10 late
  frames flip phase vs noflip phase, GPU per 256 chains (less memory traffic), faults, Luca's eyes (tearing, flashes).

### 2026-12-22 12:45 — round 77 (payload-metal37-750sb + drop-air54): 0204 works, switched itself off; 0205
- Builds: xnu run 51027005870 (0204). metal2: Homebrew has no Intel bottles any more, so `brew install llvm` on
  macos-15-intel compiled LLVM (35+ min); metal2.yml (674f742) takes llvm-as from rustup's llvm-tools on x86_64
  (rust bootstrap dist.rs LLVM_TOOLS ships llvm-as; it only assembles the self-test fixtures), run 51038479523 in
  15 min. GitHub abandoned queued macOS jobs after ~15 min ("The job was not acquired by Runner of type hosted even
  after multiple attempts"; arm64 "capacity constraints" annotation). drop-air54 = drop-metal 51043455275.
- Files air+fetch77 / log-area77. backboardd pids 212 "1-air", 294 "2-air+noflip", 330 "3-air", 352 (restart).
- 0204 worked from the first swap: "air5: frame N (720x1604, format 80): drawn in place" for all three frames; 670
  switches in ~45 s, 0 late; the 0141 line's "copy" fell from 2611-2877 us to 194-481 us average. Then "three shadows
  did not reach their frame (marks left)" and the scanout stayed off for the rest of the boot (air5 then counts every
  shadow as "no frame free"). So the noflip A/B compared copy against copy: late frames 7.8 % / 8.2 % / 9.3 %.
- The START watch: "next start 7206-8209 us avg" after every switch: in the 60 Hz mode (90 Hz panel) the blanking is
  ~7 ms, and the presenter (CPU 7) polled through it; the frame left was busy until then, so 7-14 % of shadows found
  no frame free.
- backboardd 330 crashed in phase 3 (scanout already off): SIGSEGV, far 0x10b020030 = 0x30 past a 16 KB VM tag 51
  (LAYERKIT) region, pc 0x1fe529e70 lr 0x1d03abffc, slide 0x2ca28000 -> unslid pc 0x1d1b01e70 lr 0x1a3983ffc: the
  SAME crash as rounds 74 and 75 (not only in measuring phases, as written then; Luca: after the widgets page). Frames
  of the bt are all in QuartzCore (unslid base 0x188284000, e.g. bt[0] QuartzCore+0xb365c). Named next round on the
  phone with sweetsym (drop-air55 rootcmd).
- Luca saw a flash of the Home screen going to the App Library and stutters in animations; most of his time was with
  the copy path (scanout off after 45 s), asked whether he saw the flash before this round.
- **0205** (xnu/patches/0205-mt6768-fb-scanout-gpu-wait-free-at-switch.patch, SweetFramebuffer.cpp only): marks found
  at the swap -> wait for the chains submitted by now (sweet_mali_submitted, 20 ms max), look again; still marked ->
  the picture shown stays (no CPU scaling); 8 in a row -> off. A switch in the blanking frees the frame left at once
  (OVL reads the layer address at frame start; at the frame done it has read the old frame to its end; Linux
  mtk_crtc_ddp_irq -> mtk_crtc_ddp_config writes in the same window). START watch only with sweetfb_flipsof=1. The 10 s
  line gains "marks found N (GPU waited avg/max us) (0205)".

### 2026-12-22 14:30 — round 78 (payload-metal38-750sb + drop-air55): 0205 works; crash cause found (0207); 0206, 0208
- Files air+fetch78 / log-area78. backboardd pids 212 "1-air", 295 "2-air+noflip", 331 "3-air"; no backboardd crash.
- 0205: the scanout stayed on in both direct phases: 67590 switches (30 late), 41 marks found, 7 undrawn after the wait,
  24 "same", 632 none free, 2789 CPU copies (nearly all of the noflip phase). Presenter copy in the scripted openings
  307 / 2959 / 258 us; swaps never shown 2.5 / 4.3 / 2.6 %; late frames (air10, done over 20 ms after the last) 6.9 /
  6.7 / 7.4 % (131/1909, 108/1615, 120/1619; about half "commit late", half GPU). So the direct path takes the CPU copy
  away and loses fewer frames, but the late frames do not come from the copy.
- sweetsym gave nothing: sweetroot's `write` cuts the line into words in place first, so rest_of_line saw one word and
  wrote an empty file. Fixed in tools/sweetroot (ships with the next pbwrap build); drop-metal.yml's new input `symin`
  ships /var/sweet/sym.in as a file, named into /var/tmp/sweetair-sym.txt (before "sweetshot-*" in the fetch).
- **The backboardd crash of rounds 74, 75, 77: cause found in our kernel (0207).** pc 0x1d1b01e70 = libsystem_platform
  +0xe70 (image list of the fetch's crash reports), caller 0x1a3983ffc in a library none of our reports lists, called from
  QuartzCore+0xb365c. far 0x10b020030 lies 0x30 into a hole of exactly 16 KB (0x10b01c000-0x10b020000 below it,
  0x10b024000 above). A surface's state page is one 16 KB page, bulk attachments at +0x30 (2026-10-17, lock result):
  the state page of a view the kernel had unmapped under its user. IOSurface.framework lets go in two steps, trap 4
  (under its lock) and trap 5 (after it); ours released at both, so a lookup of the same surface by another thread in
  between lost its new view to the first thread's trap 5. HakiOS's MiniIOSurface.cpp (fa0e15f, trapDetach/trapRelease)
  has the two apart and says why. 0207 does the same; also two first lookups at once = one view. NOT yet proven on the
  phone: look for "looked surface N up again between the two steps" (each was a crash before) and no more crash.
- **0206**: a swap shows the shadow bound to it at the swap. The presenter looked a surface's newest shadow up at the
  present; CoreAnimation alternates two surfaces and does not wait (SwapWait returns), so frame N+2's shadow could be shown
  in N's place (undrawn marks, or a half-drawn copy), then N+1: a step back -- a candidate for Luca's flash going Home
  -> App Library. Host simulation of the sweet_mali.c bookkeeping (200000 frames, presenter 0-2 swaps behind): 21601
  wrong pictures before, 0 after, no frame handed out while bound.
- **0208**: frame done -> next start is 7.2-8.2 ms in the panel's 60 Hz mode (round 77's watch), L0 is read at the start,
  and the presenter always waited for the NEXT frame done (9-16 ms on average). A frame ready up to 1.5 ms before the
  start is shown in that blanking: ~22 ms instead of 16.7 for a frame. Same idea as late latching / Android's frame
  pacing (developer.android.com/games/sdk/frame-pacing: a frame that misses its refresh by little costs a whole one).
  And a real stutter count: the "cadence (0208)" line, refreshes without a new picture within a movement and whose fault.
  air10's "late" is GPU-done to GPU-done and says little about the picture. Host model: swap to scan 36.5 -> 22.5 ms at
  10-18 ms of GPU, no picture outside the blanking; the count of missed refreshes stays about the same there (one per
  movement, when the queue grows by a refresh) -- if the phone says the same, next is holding a movement's first frame
  back one refresh when the frames before it needed it (Swappy's pipelining).
- abtest token "noearly" (sysctl sweetmali.fbearly 0) for the A/B.
- Seen, not looked into: "hfs_clonefile: cluster_write failed - 34" 369 times; assetsd sig 6 (photo library, known).

### 2026-12-22 20:10 — round 79 handed over; research: the "chip limit" is mostly CPU and GPU in a row, not the GPU
- Round 79: payload-metal39-750sb (metal38 + kernel 0206-0208, xnu run 51074614310, sha256 e3702d4b...) + drop-air56
  (drop-metal 51071721151, sha256 5d286b12...). Nothing read yet.
- Luca (20:54 local): find a way round the limit, "un modo ci sara' per non caricarla tutta".
- **Round 78's air10 lines counted again.** 206 heavy late frames (9+ passes, 20-60 ms after the one before):
  134 (65 %) = CPU part (recording + encoding) and GPU each under 16.7 ms but not one after the other; 28 (14 %) CPU
  part alone over; 23 (11 %) begun late (> 4 ms after the last done); 17 (8 %) GPU alone over; 4 other. Medians: CPU
  part 7.6 ms, GPU 12.7 ms (queue included, so the GPU share is if anything too high). So overlap, not less GPU work,
  is the first lever. 65 % is a ceiling (each frame taken alone), not a forecast.
- air39's split in phases 1 and 2: 49 % of the frames were made before the one before was done (overlapped already),
  33 / 29 % within 4 ms after its done (CoreAnimation waited for it), the rest later. Open: what makes CoreAnimation
  wait. earlydone (round 72) left ~35 % of the frames within 4 ms of the REAL done, so it is not the completed
  handlers alone.
- Apple (tech talk 10855, "Explore UI animation hitches and the render loop"): "To avoid hitches, the system may switch
  to triple buffering, where the render server is given one extra frame duration to complete its work." It does not say
  when. HakiOS (userland/src/inject.c, caenv) names CoreAnimation's own switches CA_LOG_TRIPLE_BUFFERING=1 and
  CA_FORCE_DOUBLE_BUFFERING=1. Our plug-in already sets CA_DISABLE_FRAMEBUFFER_COMPRESSION in ca_plain_framebuffer(),
  so the log switch can go there; whether CA reads it after the bundle loads is not checked.
- Double against triple buffering on a Mali G72 (Vulkan samples, swapchain_images): 30 against 60 fps with the same scene.
- Correction to round 75: the fill-rate floor there used 1 pixel per clock and core. Arm's GPU reference sheet
  (documentation-service.arm.com/static/6659a973876c8d213b7870b5) lists the G52 at 2 pixels and 2 texels per cycle and
  core: a 750x1670 layer >= 0.35 ms at 900 MHz, not 0.7. "Near the hardware limit" does not hold; where the rest goes
  needs the GPU's performance counters (PRFCNT; Linux drivers/gpu/drm/panfrost/panfrost_perfcnt.c does it on Bifrost).
- Fewer pixels in motion: round 74's air26 windows, 2104 frames, 12.42 ms a frame: 750x1670 passes 10.0 (81 %), shadow
  1.41 (11 %), small passes 1.0 (8 %). The big passes at 0.8 linear: ~8.8 ms if all of their time went with the pixels
  (it does not: a pass has a floor of ~0.2 ms), so about a quarter less. Road: air44's private frame texture made smaller,
  viewport/scissor scaled, the shadow pass scales up. Open: CoreAnimation redraws only what changed, so a change of scale
  must carry the old picture over. Android does the same for games (Game Mode, WindowManager backbuffer resize: "up to
  30% of GPU").
- Found on the way, not checked: pan_cmdstream.h panfrost_overdraw_alpha() tests `!info.enabled` for "enabled"
  (looks inverted); passes that begin with PBGRABsovXm_TcimA2Xhf_Isrc cost 9-11 ms each (53 of 358 frames in one window
  of round 74).
- Not readable today (fetch limit): QuartzInternal's CADebug.h; Scion-Project/hackios-xnu-kernel PR 170, whose title says
  SpringBoard has 30 fps caps of its own.
- Order: (1) round 79's cadence line, (2) CoreAnimation overlapping always, (3) counters, (4) fewer pixels in motion.

### 2026-12-22 21:20 — round 79 (payload-metal39-750sb + drop-air56): 0208 helps, a new crash found and fixed (air51)
- Files air+fetch79 / log-area79. backboardd pids 213 "1-air", 296 "2-air+noearly", 327 (after its crash), 351 "3-air".
- **0208, scripted replay windows only:** pictures on time 96.9 / 95.7 / 97.5 %, refreshes missed per 10 s ~10 / ~14 / ~10
  (early on / off / on), so about a third fewer. What is left is split between "swap late" and "GPU late". Whole phases (with
  the start-up windows, 100-120 "swap late" each): 118 of 1998, 326 of 2014, 349 of 2595.
- **0206:** 6686 pictures bound at their swap, 55 of them with a later one drawn by then: 55 wrong pictures before. Luca saw no
  flashes at all this time.
- **0204/0205:** 69896 switched, 8 late, 2 undrawn, 598 CPU copies, 600 none free. **0207:** the old crash did not come back; no
  "looked up again" line either, so nothing proves an avoided one. sweetsym names it: _platform_memmove+0xb0 <-
  IOSurfaceClientGetBulkAttachments+0x44 <- QuartzCore, as 0207 had worked out from the numbers.
- **New crash:** backboardd 296, ~105 s into phase 2: sig 10 code 2, a WRITE at 0x120f64000, the first byte of a 16 KB
  read-only region (tag 21, a surface's state page). memmove+0xd0 <- util_copy_rect <- panfrost_ptr_unmap <-
  u_default_texture_subdata <- rwa_texture_write+0x1d8 <- rwm_texture_write... (copy-in) <- QuartzCore. In panfrost_ptr_unmap it
  is the branch that turns a texture written whole 8 times (LAYOUT_CONVERT_THRESHOLD) from tiles into rows in the same buffer.
- **Cause (air51):** rows are aligned to 64 bytes, tiles to 16 texels. With 4 bytes a texel the two need the same; with 1 or 2 the
  rows can need more (computed for widths 8-750, heights 8-399: tens of thousands of sizes leave even the 16 KB pages we map).
  Mesa 25.0.7 has only `assert(data_size <= panfrost_bo_size(bo))`, compiled out in a release build. Mesa 26.3.2 (Ubuntu's
  mesa_26.3.2.orig.tar.xz, src/gallium/drivers/panfrost/pan_resource.c, the same function) makes a new buffer there. Not
  proven: which surface it was. The two sizes in the log do not leave their pages (BGRA 710x188, LA08 162x126), but the log
  names only the first surface of each kind. The other explanation, a buffer whose first page was unmapped under it, is not
  excluded; if the crash comes back with air51 in, look there.
- **Where CoreAnimation waits:** heavy late frames of round 79 by when they were made, against the frame before's done: a peak at
  2-5 ms after it (~40 %), a second at 12-16 ms (~25 %, the next refresh), few before. CoreAnimation swaps two surfaces only
  (4, 5, 4, 5 in the first 16 swaps, the ones logged), and the display driver offers it no swap-complete or frame-info
  notification: only the refresh. So something tells it "done" and only then it starts the next frame.
- **Round 80 prepared:** air51 (the fix), air52 (by which calls CoreAnimation starts each frame), tools/sweetqc (QuartzCore's
  code out of the phone, to read how it decides to draw a frame ahead). One phase only ("0 air"), so no planned restart:
  any restart of SpringBoard is a real crash. Kernel unchanged (payload-metal39-750sb).
- Built: air-ios 51160922838 (5d22281), drop-air57 = drop-metal 51163071123 (metal2 51067833106; sha256 c8643d1c...), handed to
  Luca 21:36 local. Read: "air51:" lines, "air52: road" lines, sweetair-qc-* (rebuild the sections: base64 + zlib a section).

### 2026-12-23 09:30 — round 80 (payload-metal39-750sb + drop-air57): why CoreAnimation waits for the GPU; 0209, 0210
- Files air+fetch80 / log-area80. One phase, no crash: one backboardd (212) and one SpringBoard (213) the whole boot. air51 not
  proven (no line of the old case).
- Cadence, whole boot: 2372 pictures, 94.4 % one refresh after the last; 185 refreshes missed: 84 swap late, 100 GPU late,
  1 other. After a still minute the first frames take 10-40 ms of our own encoding (3-5 otherwise).
- **CPU and GPU in a row, the cause:** IOKit's default lock around our GPU user client. A client that names no
  kIOUserClientDefaultLocking* property gets a read/write lock: shared in externalMethod, exclusive in IOConnectMapMemory
  (xnu-8796 iokit/Kernel/IOUserClient.cpp is_io_service_open_extended; iokit/IOKit/IOUserClient.h, "2022 IOUserClient"). The
  driver's completion thread sits in SYNCOBJ_WAIT for every frame, so the display thread's first new texture of the next frame
  waited for the GPU to end this one. The sampler had it: the third most common wait of the display thread is mach_msg <-
  IOConnectMapMemory <- drmMap <- panfrost <- rwa_texture_create. XNU itself leaves out kexts that depend on IOSurface (GPU
  drivers). No other port looked at names the property for its GPU client. **0209** turns it off for ours.
- The frames' starts, without that lock counted: exactly 60.000 Hz (a software timer), against the panel's 16.715 ms. They slide
  48 us a frame, a turn in ~5.8 s; the time a frame has until its last chance goes from ~6 to ~22 ms and back. iOS 16 moves the
  timer only to the times of frame info. **0210** answers selectors 73/74 with one key, Presentation_time, and sends it.
  Protocol in the patch's header, read from iOS 16's own framework on the phone (tools/sweetqc; nothing of it in this repo).
- The lead of 12-22 20:10 is dropped: CA_LOG_TRIPLE_BUFFERING / CA_FORCE_DOUBLE_BUFFERING are not what makes CoreAnimation wait.
  CA_FORCE_TIMER=1 (frames started by the refresh notification) would need the interval as the third value; ours is a counter.
- SpringBoard asks for 20-30 fps itself in some animations: tools/sweetsbar raises requests under 60 to 60 (02960db; source:
  Scion-Project scion sb_fps; `fps=0` in /var/sweet/sbar.args = off; log /var/tmp/sweetair-fps.log).
- Sources: Scion-Project/hackios-xnu-kernel PR 163 (frame info on the Galaxy S9, iOS 27: phase locked, 1.7 fps lost there) and
  PR 170 (SpringBoard's caps); apple-oss-distributions/xnu xnu-8796 (default locking).
- **The slow first seconds after a still minute** (10-40 ms of encoding): not new pipelines or textures. For ~12 s from Luca's first
  touch after two still minutes, each draw cost the display thread 2.35 times its usual CPU (state 39 / draw_vbo 38 us against
  16 / 16; 24759 draws), with hardly any waiting for CPU 6, a normal GPU and 28-31 C; then normal again. 1999 / 849 MHz is 2.355:
  the A75s seem to lose 0193's clock for a while. **0211** measures the core's real clock and load time in the GPU client's calls
  and says the PLLs' registers when it drops. (The first windows after a start are slow too, but there the pipelines are made.)
- **Round 81:** kernel with 0209 + 0210 + 0211 (payload-metal40-750sb, sweetfb_fidelay so that the first half of the replay runs
  without times and the second with them) + drop-air58 (sweetsbar's 60 fps). Read: "a wait for the GPU no longer holds up"
  (0209), air10/air52 (frames made before the one before was done: should rise), the mapping wait gone from the sampler, the
  0208 cadence before and after "times sent from now on" (0210), sweetair-fps.log. "SWEET CORE" lines (0211).
- 11:10: **0211 says more** (no kernel with the first form was ever built): in the slow window the display thread was on CPU 6 (the
  sampler: 1258 of backboardd's samples there at t = 237 s), so it is the core that slows. Also said, at the start and whenever
  the clock drops: the dividers and sources behind the PLLs (MCUCFG 0x0c53a2a4, 0x0c53a2e0), FHCTL's channels, and MediaTek's
  clock firmware, which Android leaves running on the SSPM: its steps, voltages, limits and its log of changes in the memory it
  shares with cpufreq (0x00110c00). It set 849 MHz when Android let go and knows nothing of 0193; a new entry in its log near a
  drop would name it. Source: MediaTek's cpufreq_v2 for the MT6768 (plat_k68) in github.com/Badmaneers/kernel_realme_even-6.6.
- 11:25: **0213**, on top of 0211: when the A75s are found slow, the keys thread runs 0193's steps again (same checks: PLL at /2
  and 700-1300 MHz, sane voltages, each read back; at most 8 times a boot, 2 s apart) and says the voltages of that moment. If it
  is the PLL that went back to 849, the slow seconds end within half a second of the first touch, in this same round; if it is
  anything else, nothing is touched and the line says what it found. sweetbigagain=0: only 0211's lines.
- 11:35: **the widgets page's 17-22 ms passes: the GPU's bin sizes** (air54). The chain times of round 80 joined to the driver's
  tags: 750x1670 passes with 9 draws and 13 buffers of varyings 17.3-20.8 ms, 46 of them in 2.5 s of widgets page (25-30 frames a
  second there); passes with 6-15 draws elsewhere 1.7 ms. They are the battery ring, 9216 one-pixel-high triangles (air24, fix38):
  November's fix39 (GL path) had taken them off the GPU, the Metal path never did. Why a small triangle costs ~1300 cycles: the
  G52 MC2 has two tiler levels, and Mesa 25.0.0 began to give such GPUs the two largest (512 and 1024 pixels), so 1024 tiles walk
  every triangle of a 512-pixel square. Mesa 25.2.0 spreads them (32 and 2048 pixels). All our passes pay it, by their number of
  triangles. Sources: Mesa's release notes 25.0.0 and 25.2.0, src/panfrost/lib/pan_util.h of 25.0.7 against pan_desc.c of
  26.3.2; PanVK 26.2.7's own dump on this phone (hierarchy mask 130 = two levels). Expected: the ring's passes near 2-3 ms;
  the rest to be read: round 81 tries four masks in turn (abtest token `bins`, five minutes), the tag says each pass's.
- 11:40: air55: the same spans' vertices written once, straight into the upload buffer (tools/air/README.md "air55"). GitHub has
  Macs again: the first air-ios was picked up at 11:32.
- 11:45: air54's switch renamed `air_bins` (air_levels was air38's already) and its trial of four masks ends after five
  minutes, so that Luca then sees the real thing. air-ios 51310343129 (c035ed8, before this and air55) built: the fallback.
- 11:55: GitHub gives no Mac again (10:38 UTC requests dropped at 10:53: "not acquired by Runner of type hosted"). Round 81
  is split so that the phone does not wait: **round 81 = payload-metal39-750sb (as it is) + drop-air58** (drop-metal
  51314625318: air-ios 51310343129 at c035ed8 = air53 and air54, sweetsbar 60 fps from Linux, metal2 51067833106; abtest
  "0 air;replay 45 12", mask 0x82 all the boot: compare the widgets page with round 80's 17-22 ms); **round 82 = the new
  kernel** (0209-0213), payload-metal40-750sb, with the driver of 95cc7b6 (air55, token `bins`) if it is built by then.
  With the kernel of metal39 the shim's questions go unanswered and it asks as before (read in its source: SUBMIT looks at
  one bit of `requirements`, WAIT_BO never at `pad`). sweetsbar from Linux: every function it imports is in iOS 16, signature
  pages right, layout as the Mac-built libraries'; first time on the phone. If SpringBoard does not start: giro81/
  payload-metal39-750-salvataggio.bin (no sweetenv).
- 13:35: the kernel is built after all (xnu 51318410596, ede4681, macos-15-intel; no errors but the usual patches skipped;
  zip 16e98549...), and Luca had not booted drop-air58 yet: rounds 81 and 82 are one again. **Round 81 =
  payload-metal40-750sb (a9d3c57f..., kernel cb5b91a6...; boot-args as metal39's but sweetnull=AegirPoster and
  sweetfb_fidelay=227) + drop-air58** (air53, air54, sweetsbar 60 fps; without air55 and `bins`, no Mac for the driver).
- Boot-args: at most 607 characters, 593 used. sweetfb_fidelay=227 fits with sweetnull=AegirPoster (CollectionsPoster left out:
  its copies of stderr were for the wallpaper crashes of November and are read no more): 595.
- 13:50: **Round 81 booted: "molto meglio, piu fluido"; stutters left, and gestures that stop halfway** (home to App Library
  waits for another tap). **Patch 0214, the touch**, both causes ours, from the gesture lines of 59 boots (889 gestures):
  (1) the IC tells a lift once; read while the IC writes it, it comes out torn and then only "nothing new" (ff) follows, so the
  finger stayed down until the next touch: 11 times for 0.3-2.7 s, 2 of the 40 of round 81; (2) a transfer without its finish
  flag was waited for with 20000 delay(1), and delay() blocks the thread here (xnu osfmk/arm64/machine_routines.c,
  ml_delay_should_spin): 250-650 ms without touch, 18 times. Now: 3 ms by the clock, controller reset as Linux's
  spi-mt65xx.c does after each message (v6.6, mtk_spi_reset), reads made again at once, and a finger lifted after 120 ms
  (moving) or 250 ms (still) of "nothing new", dated just after its last report; hid-multitouch.c does the same after 100 ms
  (MT_QUIRK_STICKY_FINGERS). Read: "lift never came" (how often), "it had not lifted" (the times are too short), "nothing
  new, in a gesture" (if the body still says where the finger is, its absence = lifted, and the wait can go).
- 14:10: **Round 81's numbers** (payload-metal40-750sb + drop-air58; scripted gestures, against round 80's): missed refreshes per 1000
  pictures 67 -> 33 for iOS late (0209, 0212 + air53), 44 -> 37 for the GPU late; on time 92.3 -> 94.9 %. Widgets page: the big pass
  17-22 -> 6.7 ms (air54), the frame's GPU time ~5 ms, but its encoding 12-20 ms: sweet_air24_lines_as_quads is the first of our
  functions in exactly those windows (tools/air/names.py) = the ring's lines, air55, not on the phone yet. A75s at 1990 MHz all the
  boot (0213 not needed). 0210's frame info never got its times: the boot ended before 227 s + a phase; still unjudged.
- What is left in the scripted gestures: the frame of 16 passes and ~105 draws, 16.3-17.2 ms of GPU, just over a refresh (16.7), in
  every round of the script. By pass: the home screen 6.5-7, two to four re-entries of 1.3-1.9 each, the scaling to the panel 1.3.
  **air56**: that scaling pass read back the picture it covers (4.6 MB, DontCare taken as Load). Round 82 also tries air44 again
  (`fbafbc`): round 73 measured -6 % GPU time and no fewer late frames, but then iOS's own delays hid it; 6 % of 16.8 is 1 ms.
- **No Mac for the driver any more**: air-linux.yml / tools/air/linux (README "Built on Linux"): 2 min 20 s, same exports and same
  imports as the Mac's library. Every air-ios run asked for since noon was dropped in GitHub's queue. The kernel still needs one.
- 14:15: **Round 82 = payload-metal41-750sb (0214, sweetfb_fidelay=100: counted from the first client, ~122 s of uptime, so that the
  times start in the middle of the script) + drop-air59** (drop-metal 51340048487, 7fbbaf3e...: air-linux 51339349418 at 9744370 =
  air55, air56, `bins`; the first driver library built on Linux; metal2 51067833106, sbar 51307545731; abtest "0 air+fbafbc;replay
  45 12"). The kernel waits for a Mac (xnu 51338259351). To read: "0214" lines; time of the "720x1604" chains and their tag (rtLcw);
  "rtApw" on 750x1670 and GPU ms of the 16-pass frames against 16.3-17.2; encoding on the widgets page against 12-20 ms; cadence
  before and after "times sent from now on". If the screen stays black: drop-air58 back, the Linux library first of all suspects.
- 14:25: Round 82 handed over: payload-metal41-750sb.bin sha256 604edcabae79..., kernel from xnu run 51340428644 (c6c0270, macos-15;
  kernel.development.sweet c6e0bdde89ce..., only the 11 usual patch-skip "error:" lines), device tree and boot-args as in metal40 but
  sweetfb_fidelay=100 (595 characters); drop-air59 = drop-metal 51340048487 (zip 7fbbaf3e8d2a...), against drop-air58 only the driver,
  abtest and root.cmd differ. Back: drop-air58 + payload-metal40-750sb.
- 14:40: **Round 82's result.** Luca: the finger is "tutto ok"; still lag in animations, app switcher and transitions; home to the
  widgets page starts 0.5-1 s late. The Linux-built driver works. 0214: 35 real gestures, longest hole 25 ms (541 before), one
  finger lifted by the fix, none wrongly. Pictures one refresh after the last: 95-97 %, 0210's times change nothing visible.
  First minute after the home screen: all cores 70-90 % busy: SpringBoard, PosterBoard and its posters, ReportCrash (86 % of a core:
  assetsd dies 3 times, contextstored once), nanotimekitcompaniond started again every ~10 s.
- 14:40: **The interface runs on the slow cores.** One cluster of eight equals; choose_processor() takes the last CPU if idle, else the
  lowest idle one: always an A55. CPU 7 (A75) 2-12 % busy with the script running; in round 81's widget swipe 397 ms without a
  picture with the GPU idle. **0215**: threads of base priority 46-63 go to CPU 7 when idle or doing something lesser, then to
  CPU 6 when idle, into that core's own queue (the shared one is looked at first by the core the interrupt woke, CPU 0). Sources:
  Linux v6.6 Documentation/scheduler/sched-capacity.rst 5.1.2 and fair.c select_idle_capacity(); XNU's Edge scheduler. The script
  now alternates sweetfast 0/1/2 round by round ("SWEET REPLAY: fastcore N"). Not proven yet that this is the whole delay.
- 14:45: Round 82 against 81, scripted gestures only (the display's own count, ~250 pictures per 10 s): refreshes missed because the GPU
  was late 9-28 -> 2-4, because the swap was late 3-8 -> 2-4; on time ~95 -> ~98 %. Three changes at once (AFBC frame again, air56,
  0210's times), so not told apart; air56 seen at work: the 720x1604 pass is "clear" now, no longer a read of the old picture. In
  the first minute, by hand: swap late 40-57 per 10 s. So the script's figures are good and the real lag is the CPU side.
- 14:45: **drop-air60** = drop-metal 51346793089 (zip 119affcf...): driver as drop-air59; abtest "0 air+fbafbc+noprof;replay 45 15" (our
  sampler off: ~10 % of a core, and the display thread stopped every 8 ms); new inputs `svcoff` (ReportCrash off through sweetsvc:
  crashes stay in the kernel's CRASH lines, no .ips any more; back with /var/sweet/svc-enable) and `agentoff` (disabled.501.plist:
  com.apple.nanotimekitcompaniond, Apple Watch faces; whether iOS's launchd reads that file is to be seen: `exec
  nanotimekitcompaniond` every ~10 s or not). Both count from the SECOND boot after the drop. `symin`: assetsd's and
  contextstored's crash of round 82 by name. The first boot after any drop starts backboardd and SpringBoard twice.
- 15:20: **The kernel without a Mac.** GitHub dropped every Mac job asked for since 14:40 (15 min each, "not acquired by Runner").
  A finished xnu run already holds what a relink needs: `kernel.development.sweet.link/*.a` (all 1105 objects in link order, with
  the arguments) in xnu-kernel, the patched source and generated headers in xnu-buildtree. ld64 from cctools-port (branch
  973.0.1-ld64-609, builds on Linux in 40 s; Luca's OK 15:05) links round 82's objects into a kernel with the Mac's segments and
  sections and 82157 of its 82159 relocations (missing: libfirehose_kernel, Xcode's libcc_kext, the CTF section, which nothing
  here reads). `tools/xnu-linux/` + workflow xnu-linux.yml (starts on a push there; Luca's OK 15:13): the clang of Swift 6.0 (the
  source branch of Xcode 16.0's), first the changed files unpatched against the Mac's objects, then the patches after
  BASE_LAST_PATCH. xnu.yml also keeps an artifact xnu-objects from now on.
- 15:35: **Round 83's kernel, compiled and linked in the container** (the two Mac jobs of 15:13 dropped as well). Swift 6.0.0's clang
  from its official Docker image (library/swift:6.0.0-noble, swiftlang/swift-docker), ld64-609, the tree and log of run
  51340428644. Unpatched against the Mac's objects: sweet_touch.c, processor.c, sched_clutch.c the same bytes; sched_prim.c and
  SweetFramebuffer.cpp the same symbols and all but .text/.const the same (jump tables kept with the constants instead of next to
  the code, a few compares in another order; 6.0.3's clang does the same). Xcode's `__builtin_xnu_type_signature/_type_summary/
  _types_compatible` are not in Swift's clang: build.py fills them in, the signatures read from the Mac's own object. Libdispatch's
  firehose_buffer.c compiled from source (OS_ATOMIC_CONFIG_STARVATION_FREE_ONLY=0 as in its xcconfig). The kernel (77dd7cb4...)
  against round 82's: every segment at the same address and size, names only 0215's added, only the profiling runtime and __CTF
  gone, 82165 pointers, none outside the kernel. **payload-metal42-750sb** (085b3338...) = metal41 + this kernel +
  sweetprof=SpringBoard. Never booted yet. Goes with drop-air60; judge on the second boot. Back: metal41 + drop-air59.
- 19:05: **Round 83's result** (payload-metal42-750sb + drop-air60, half an hour by hand). Luca: stutters still there, "ma ci siamo
  quasi"; some apps crash; the wallpaper gallery shows no previews, the wallpapers themselves are fine except Pride (minor fixes,
  for later). No crash of the kernel, SpringBoard or backboardd: the first kernel linked without a Mac is good.
  - Scripted gestures, 20 a mode (sweetfast 0/1/2): swap late 38/9/14, GPU late 5/11/8, longest standstill 568/150/167 ms. The two
    page gestures drew nothing: Settings was open when the script began.
  - By hand: 20696 pictures, 92.5 % on time (script part 96.5 %); refreshes missed: swap late 1837, GPU late 765.
  - Processor side, four causes: (1) `delay_for_interval(100 us)` sleeps, so the presenter woke CPU 7 ~100 times a frame above
    everything else; (2) CoreAnimation's and air3's display threads, both bound to CPU 6, waited for each other 457 times for more
    than 4 ms; (3) 69 % of the interface's time outside CPU 6 was on the A55s, CPU 7 11-19 % busy; (4) the refresh was told to
    CoreAnimation by a coalesced timer, up to 1 ms late and with the wrong time.
  - Graphics side: the GPU is busy without a break for 45 s in all, in stretches of 0.3-4.3 s; there frames are late whatever the
    processor does. Clearest: the screen lighting up (side button): 14-19 passes, 20-23 ms a frame, 10.4 ms of it in one chain on a
    full-screen target. "Our encoding" is 16-19 ms there because the driver, needing new buffers, waits three times a frame for the
    running chain to end (sweet_mali_mapped()). In ordinary frames that is rare.
  - Crashes: assetsd 15 times (an uncaught exception ~0.5 s after its start) and what needs the photo library: MobileSlideShow 9,
    fileproviderd 6, PhotosFileProvider 6, PhotosPosterProvider 4; Preferences 3 (SIGTRAP, the same address each time),
    mediaserverd 2 (null pointer), MBPrebuddyFollowUpExtension 2, BatteriesWidgetIntentsExtension 1. None in the driver.
    `agentoff` does nothing (nanotimekitcompaniond started 94 times); ReportCrash off works.
- 19:05: **0216: the interface stays on the A75s** (its header has the parts). Looked up: XNU's doc/sched_clutch_edge.md (Edge
  scheduler rebalance), docs.kernel.org scheduler/sched-capacity.html (misfit tasks), source.android.com jank_jitter. Tried off the
  phone, the kernel's own functions in a program that plays 8 cores and a made-up load (144 runs, half with priorities changing):
  time of the interface on an A55 with an A75 idle 61.0 -> 1.0 % (light load), an app's main-thread frame 12.3 -> 5.2 ms, 24.9 ->
  10.7 ms at 2.2 times the load; a thread kept for a fast core never waits 2 ms. It found three mistakes: two threads taking one core
  from each other without end; a kept thread left behind for 7 ms; a fast core taking the other's kept thread before its own. The
  figures are of the made-up load: the phone has to say. The presenter's sleep tried against a made-up panel (240,000 waits, up to
  one wake-up in five late by 0.3-3.3 ms): no refresh missed, 4-8 looks instead of 20-70, the frame done seen 43 us after instead
  of 76.
- 19:05: **0217: measures only.** The GPU's time by size of target (Mesa 25.0.7 genxml/v7.xml, "Fragment Job Payload"), the waits
  for a change of mappings, a log half as long.
- 19:05: **Round 84 = payload-metal43-750sb** (7f0cda26...; kernel c46a65ed..., built in the container; sweetmalislow=4000) with
  drop-air60 as it is, so the first boot counts already. Never booted yet. Back: payload-metal42-750sb.
  Next: name the 10 ms pass and make it cheaper; the driver's passes of a late frame in the log; names for the crashes of
  Preferences, mediaserverd and PhotosPosterProvider; assetsd's exception text.
- 20:00: **Round 84's result** (payload-metal43-750sb + drop-air60, first boot, ~5 minutes: the script, then ~25 s by hand). On time:
  whole boot 98.0 % (round 83: 93.1), script 98.8 (96.5), by hand 97.2 (92.5; few pictures, still to be confirmed). Refreshes
  missed because iOS was late, per 1000 pictures: script 1.0, by hand 18.1 (82): 0216 did its part. Because of the GPU: 11.0 and
  18.1 (33.9). sweetfast 3 against 2: the same. No crash but the photo library's (assetsd).
  - What is left in the script is one thing: two late pictures each time the notification centre opens (29 of 33). In the 12 frames
    of an opening there are ~60 changes of the GPU's mappings, and each waited for the running chain to end with the queue held
    (41-61 ms in all; by hand 1120 changes, 379 ms, the longest 9.3 ms).
  - GPU time by target (0217): 752x1680 2.83 ms a chain on average, 720x1616 0.80, 192x432 0.40, 64x64 31 us; between two chains
    15.6 us without work, 37 ms in the busiest second.
  - **The grain on text for a second after App Library -> home** (Luca: "e' lo sfondo sfocato che rimane"): right. The passes show it:
    `750x1670 d46 | 190x420 d3 | 190x420 d2 | 750x1670 ...` for 14-25 frames after the blur's radius has reached 0. CoreAnimation
    skips the blur (its filter is an identity at radius 0) but still copies the screen at the layer's `scale` (1/4) and puts it back.
- 20:00: **0218: the GPU goes on while its mappings change.** Read: Linux v6.12 drivers/gpu/drm/panfrost/panfrost_mmu.c
  (mmu_hw_do_operation: LOCK the region, then FLUSH_PT or FLUSH_MEM, jobs running) and Arm's kbase r49p1
  (mali_kbase_mmu_hw_direct.c, the region's encoding). The entries of a table are written together and cleaned by line; pages,
  tables and release no longer happen under the driver's lock. At bring-up the kernel tests the flush with a chain of 1024 jobs
  running and uses it only if all is right. Off the phone: a model of the MMU with stale translations (24,000 changes, 730,000
  accesses meanwhile, no error; the two wrong variants fail as they must) and the queue's code under real threads with a made-up
  GPU that faults (300,000 chains, no error). Back: sweetmalimap=0.
- 20:00: **0219: the next chain first.** What a finished chain needs besides (waking who waits, lines, sums) comes after the next one
  has started, and the first 40 us of a chain are watched without sleeping. Back: sweetmalitight=0. Also: sweetmaliahead 64 and
  sweetmalislow 4000 are the defaults now (room for boot-args; `repayload.py --unset`).
- 20:00: **Round 85 = payload-metal44-750sb** (65004357...; kernel 62103740..., built in the container) with drop-air60 as it is: the
  first boot counts. Never booted yet. The script's rounds alternate maplive 1/0. assetsd's own error text goes to the log this
  time (sweetnull=...,assetsd and sweetenv=...;assetsd:OS_ACTIVITY_DT_MODE=YES). Back: payload-metal43-750sb.
  Read: "SWEET MALI: N flushes while a chain of 1024 jobs ran", "changes of the GPU's mappings", "SWEET REPLAY: maplive",
  "idle in those chains", "|assetsd|".
  Next: the grain (drop-air61); sizes of big textures rounded up, so a growing one is reused (panfrost_bo_create rounds to 4 KB).
- 20:30: **Round 85 goes out whole** (Luca, 19:59: "aspetto che fai tutto in un colpo"): metal44 has not been booted; it goes with
  drop-air61, below, not with drop-air60. The first boot after a drop starts backboardd and SpringBoard twice: judge the second.
- 20:30: **air61: no grain once the blur has gone** (tools/air/sweet_air_grain.c says it all). CoreAnimation's Metal context has an
  override of every backdrop's scale (a divisor; 0 = the layer's own) that nothing in QuartzCore writes and only the copy reads.
  The library follows the passes by what they sample (screen -> small copy -> colours -> screen) and sets it to 1 while there is no
  blur on that way, 0 again when a blur begins or the copy is gone. The context is found on the stack of the thread that asks for a
  texture, by its class's table; QuartzCore's build is recognised by a hash first, any other is left alone. Looked up: `scale` of
  CABackdropLayer "0.25 typically" (gist.github.com/torarnv/8b915957196d1a88e6e2fa81c67be8cb). Off the phone (qemu, arm64, a
  made-up CoreAnimation drawing fetch85's stages): 16 grainy frames -> 1; start of a gesture, app switcher, wallpaper gallery as
  before; a context that ends, another QuartzCore, a number set by somebody else: left alone. About 2 ms more GPU in those frames.
  Back: air.args `air_grain=0`.
- 20:30: **air62: buffers in steps** (an eighth of the power of two above 64 KB), so a picture that grows a little each frame finds the
  buffer of a frame before instead of asking the kernel for 3-5 MB (freedreno and iris do so with four steps). **air63**: the list
  of passes has CoreAnimation's names of each large pass's first and last draw. air50 is out: 300 characters written for every
  draw, some 0.2-0.8 ms of processor time a frame.
- 20:30: drop-air61's other changes: `svcoff` with nanotimekitcompaniond beside ReportCrash (31 starts in round 84's 5 minutes; a try:
  sweetsvc knows only launchd's own list and LaunchDaemons, and this one may be a job of the user's domain); `symin` with round 83's
  crashes (Preferences, mediaserverd, PhotosPosterProvider, Photos, the photo file provider, fileproviderd).
- 20:30: **drop-air61** = drop-metal 51418808756 (zip 882c7e53..., 12,753,941 bytes): air-linux run 51417960749 (140254a; library
  1404520e..., 15,262,368 bytes), metal2 51067833106, sbar 51307545731, abtest "0 air+fbafbc+noprof;replay 45 15" as before; metal.allow
  left as the phone has it. To read after it: "air61:" lines in sweetair.log, the names at the end of the lines of
  sweetdrm-chains.log, /var/tmp/sweetair-sym.txt, "SWEET REPLAY: maplive 1/0", "|assetsd|". Back: payload-metal43 + drop-air60.
- 20:45: **0220: two things iOS expects of its volume** (APFS on an iPhone, HFS+ here). (1) assetsd ends in an uncaught exception 0.5 s
  after each start, and with it what needs the photo library. HakiOS-MTK met the same on its own file system and says why
  (kernel/overlay/bsd/miscfs/ramfs/ramfs.c, fa0e15f): getattrlist(2) fails as a whole with EINVAL when one volume attribute has no
  value and the caller does not ask which came back; "CacheDelete then hands assetsd a nil volume". Of what it lists, HFS+
  (hfs_vfs_getattr) leaves out only the quota and the reserve, which only APFS has: getvolattrlist() (bsd/vfs/vfs_attrlist.c) now
  gives 0 for both, as it already has defaults for the subtype, the signature and the blocks. Likely, not proven: "SWEET VOLATTR"
  lines name who asks, and "|assetsd|" has the exception's text. (2) HFS+ took the flash for a disk with a moving head and kept
  copying files to better places; the copies fail (50 in fetch85, 89 in fetch84: "hfs_clonefile: cluster_write failed - 34"), with
  the file locked meanwhile. HFS_SSD set at the mount: none of it any more. Not told by sweet_ufs (DKIOCISSOLIDSTATE), because
  that would also shorten the waits of background I/O (spec_vnops.c: 200 -> 25 ms), and our driver keeps a CPU busy for each block.
- 20:45: **Round 85's kernel is payload-metal45-750sb** (759eb1e7...; kernel 76636f93...) instead of metal44: the same boot-args, 0220
  added; Luca had not started yet. Never booted. metal44 stays as the way back for 0220 alone.
- 20:45: read in the code, for later: sweet_ufs.c moves every block with a CPU watching the controller (no sleep, one lock): two
  thirds of a CPU in the first 10 s after the start, 1.5-4.5 % in use. In fetch85's hand-driven part "encoding" was 57-267 us a
  draw against ~35 in the script: the driver's thread was waiting in the kernel for changes of the GPU's mappings (0218) and for new
  large buffers (air62), so both are in this round already.
- 21:00: **round 85's result** (metal45 + drop-air61, two boots: fetch86 + log-area86, fetch87 + log-area87): no panic, no driver crash.
  0218 and 0219 work (no wait for the GPU at a change of its mappings any more). `svcoff` works from the second boot. HFS+'s "cluster_write
  failed" lines are gone. assetsd still ends three times in the first 10 s, the fourth stays; 0220's 24 lines went to /dev.
- 21:00: **the notification centre's 4-5 late pictures** (2 before) are not ours: its list is taller now (1225-1237 pixels at the end,
  1131-1146 before), one notification more, and CoreAnimation draws the group twice.
- 21:00: **the grain is not over** (Luca's photo, IMG_0825): air61 never came on. The last 25 frames have a blur of three samples ("sb3"),
  not none. **air64** goes by the function CoreAnimation picks (thresholds read in QuartzCore's gaussian_blur): tools/air/README.md.
- 21:00: **the dearest thing the GPU does** is the home screen's own pass, 6.3-6.5 of 16.7 ms in every frame, whether something of it
  changed or not. **air65** keeps the picture of the draws that are the same as in the frame before, **air66** does not load what will be
  covered. On the way: HakiOS's `rwm_xm_blend_apply` gives CoreAnimation's "Xm" copy pipelines source-over, so a full-screen opaque layer
  blends and hides nothing from the GPU (forward pixel kill): a later lever.
- 21:20: **the storage checks itself for 2.6 of the first 10 seconds** after SpringBoard's start: 512 reads and 1024 writes read again by
  the CPU at 9 MB/s. **0221**: 16 and 16, no difference ever found. Also seen: one request at a time under one lock, a CPU spinning
  on it, ~120-130 MB/s in pieces of 128 KiB. A queue with an own thread is the next step there, after a bench off the phone.
- 21:20: **what the exceptions say**: tools/sweetexc (a library of 200 lines; objc_setExceptionPreprocessor sees each exception as
  it is thrown, with its callers) goes with 0221 into assetsd, Photos, its poster and file provider, fileproviderd, contextstored.
  READ: `grep -a sweetexc:` in the log area. Off: boot-arg sweetexc=0.
- 21:20: kern_exec.c compiled with Swift's clang differs from the Mac's object only in switch tables and in Apple's look at the stack
  (`___chkstk_darwin`) before two arrays of variable size: accepted by tools/xnu-linux/build.py from now on.
- 22:20: **round 86 = payload-metal46-750sb** (7d4078c9...; kernel c355aade..., 0221 added, boot-args as metal45) **+ drop-air66** =
  drop-metal 51440950986 (zip 5b293854..., 12,780,948 bytes): air-linux run 51440513159 (2d624f6; library f0f23a99..., byte for byte
  the one built here first), sbar 51440513106 with sweetexc.dylib (88e31e17...), metal2 51067833106, abtest and svcoff as drop-air61,
  symin contextstored's crash of fetch86. Never booted. Back: payload-metal45 + drop-air61. To read: "air64:", "air65" lines of sweetair.log,
  the times of the 750x1670 passes, "sweetexc:" and "SWEET VOLATTR" in the log area. For the next driver: `keep`'s two -1 put its 2.7 MB of
  zeroes into the file (__data); set them when it starts instead.
- 23/12 22:50 (local): **round 86's result** (metal46 + drop-air66; fetch88 + log-area88; Luca: "fluidita' meravigliosa", the grain "dura uguale"):
  no panic, no driver crash; 4,089 pictures of its boot 99.1 % on time (round 84: 98.0). air65 works: half of the screen's passes begin with
  the kept picture (5.0-5.9 draws, 3.9-4.6 screens each), four self-checks identical. What still ended its comparison: a uniform read as 16
  bits, compared as 32 with the rest of an older draw beside it (**fixed**: halves are compared), and the draws of "Tatc", which write a
  second attachment (left for later).
- 22:50: **air61 and air64 withdrawn**: CoreAnimation's own scale override was written (the log has it) and the copies stayed at a quarter.
- 23:10: **air67: the backdrop at full size, in our driver** (tools/air/sweet_air_sharp.h, README): in the frames with the smallest blur the
  picture drawn back over the screen is made from the screen itself, four (or two) times the copy's size, with CoreAnimation's own fills and
  colours repeated on it. It compares itself with CoreAnimation's copy on the phone once and goes off if they differ. Looked up: Flutter's
  Impeller blurs at full size up to a sigma of 4 pixels (CalculateScale, gaussian_blur_filter_contents.cc); ours is under 3.1 there.
  Off the phone: at most 1 of 255 from a full-size backdrop; passes with anything unknown left as they were; random passes under
  AddressSanitizer without a fault. Off: `air_grain=0`.
- 23:10: **assetsd: "assetsd requires TCCPhotosService access"** (sweetexc in fetch88), and fetch84's half hour has it at every connection, all
  day, with tccd running since long before: TCC refuses for good, not only in the first seconds. Searched for the text and for how
  assetsd asks (nothing found; Apple's phones give it by com.apple.private.tcc.allow in its signature). **sweetexc v2**: in assetsd
  alone it says what the signature holds, what TCC answers and which of TCC's questions the program itself asks; its question about its own Photos
  permission is answered yes. If it asks through another library the answer has no effect in this round, and the log tells which.
  Tried off the phone with a made-up TCC and program. READ: `grep -a sweetexc:`.
- 23:20: **round 87 = payload-metal46-750sb unchanged + drop-air67** = drop-metal 51451197441 (zip 37645e89..., 12,787,581 bytes): air-linux
  run 51450683053 (dbcda91; library 9f42879e..., 15,311,936 bytes, the one built here first; `keep`'s zeroes are out of the file), sbar
  51450682980 with sweetexc v2 (c85a05e9..., as here), metal2 51067833106, abtest, svcoff and symin as drop-air66. Never booted. Back:
  drop-air66. To read: "air67" and "air65" lines of sweetair.log, "sweetexc:" in the log area; 760x1680 passes in sweetdrm-chains.log.
- 24/12 01:00 (local): **round 87's result** (metal46 + drop-air67; fetch89 + log-area89, a video, three photos; second boot): the grain is
  still there, Photos still ends, Settings ends when Storage is opened. The gestures of the script 99.5 % on time, by hand 93 % (late
  on the processor's side, not the GPU's). No panic, no driver crash.
- 01:00: **why the grain stayed**: air67 made its picture, found it equal to CoreAnimation's copy, and then refused nearly every frame: "Tc4b
  takes the copy again". That draw's shader has no texture; the encoder still had the one of the draw before it. **air68**: only what
  a shader asks for counts (tools/air/README.md). The bench had not bound what CoreAnimation leaves bound; now it does.
- 01:30: **0222: the kernel refused what iOS's services pass on to each other.** PhotosFileProvider: "plugin has invalid sandbox or container:
  error 2 path ?"; fileproviderd: a nil URL for its container; assetsd: TCC says no although its signature has the permission. Error 2
  is what our Sandbox stand-in (0050) answered to "issue an extension", "consume an extension" and "container of a process"; tccd is the first to
  ask for one in every boot. HakiOS answers yes to all (kern_minimac.c) and reads the container from the program's environment. 0222 does
  so and writes a token of the right form, with the arguments as Darling documents them (src/sandbox/sandbox.c, observed on macOS).
  Tried off the phone with made-up programs and memory. Off: boot-arg sweetsbx=0. Likely, not proven, for assetsd; certain for PlugInKit's text.
- 01:30: Settings -> Storage ends inside PodcastsUI (a Swift trap in a block; the same three addresses in fetch84 and fetch89): Podcasts'
  page of that list. Perhaps also a container that is nil. Its last words now go to the log ("|Preferences|").
- 01:30: **sweetexc v3**: assetsd does not ask TCC itself: one place of its code asks an object of PhotoLibraryServicesCore for "7" and throws
  unless the answer is 0. The library finds that place by its form, says the names, and turns a no into a yes there.
- 01:30: noted for later, from Luca's photos: (1) Settings -> Display Zoom: both previews black with a coloured edge of one pixel; (2) the
  search field over the keyboard has dark square corners behind its round ones; (3) with the side button the screen does not go dark: it
  keeps the last picture until it is woken, then the lock screen comes as it should (known since the display works; "segnamolo e continuiamo").
- 01:08: **round 88 = payload-metal47-750sb + drop-air68**, nothing of it booted yet. drop-air68: drop-metal run 51469862792 (zip a2031c76), code
  8d7f251, air-linux 51469430025 (3424a619, byte for byte the library built here), sbar 51469430024 (sweetexc 41b48da7, the same),
  metal2 51067833106. metal47: kernel 7a7de3b4 (0215-0222, linked in the container), payload dd459f75, metal46's boot-args with
  `sweetnull=AegirPoster,Preferences` and without assetsd's OS_ACTIVITY_DT_MODE. Read: "SWEET Sandbox:" and "sweetexc:" in the log area,
  "|Preferences|", "air67" lines in sweetair.log (refused: how many, why). Judge on the second boot. Back: metal46 + drop-air67.
- 24/12 09:50: **round 88's result** (fetch90 + log-area90, second boot of metal47): Settings -> Storage opens; the grain and Photos as before.
  **drop-air68 was not whole**: it had 5 files instead of 23, neither the driver nor sweetexc. The dispatch was sent without the runs of
  air-linux and sbar, and an empty run is allowed. So the phone still had air67 and sweetexc v2, and air68 has not been tried yet.
  From now on: compare the drop's list of files ("runner runner" lines of its log) with the last whole one before it is handed over.
- 09:50: **0222 works**: tccd, cloudd and mobileassetd give extensions, passd, healthd, securityd and others take them, PhotosFileProvider has its
  container. TCC says yes to assetsd ("0 (yes)"), and assetsd, PhotosFileProvider and fileproviderd do not end any more: the only crash of
  this boot is Photos' own. tccd's address book extension is not of the known layout 3 times of 13 (yes, nothing written).
- 09:50: **Photos ends later now**, in its Metal part: "!PXPixelSizeAreaIsZero(roundedSize)" (PXGTextureUtilities.m:290), from
  -[PXGMetalRenderer _setupMetalIfNeeded] through -[PXGMetalTextureConverter _createTransparentTexture]: the picture it makes its transparent
  texture of has no size. Why is not known (nothing on the web about it). **sweetexc v4** makes that texture from a transparent 16x16
  picture of ours, says what the first eight pictures are, and writes the code before an exception's callers to its file.
- 09:52: **round 89 = the same payload-metal47-750sb + drop-air69**: drop-metal run 51548865528 (zip ad7d5a5a), code bb7333d, air-linux 51469430025
  (air68, 3424a619), sbar 51548776271 (sweetexc v4, c21c84c3, byte for byte the one built here). 23 files, the same names and sizes
  as drop-air67 but for sweetexc. Luca, 08:47 UTC: in some earlier drops Photos opened, and crashed after two or three openings; the log
  areas agree (no crash of Photos up to 23/12 13:28 UTC): its Metal part worked then. Read: "air67 (as of air68)", "air67 10s" (refused),
  "sweetexc: MobileSlideShow ... a texture". Back: drop-air67.
- 24/12, 10:13: **round 89's result** (payload-metal47-750sb + drop-air69; fetch92, log-area92). Luca: "foto non si apre, sgranatura sparita a
  tratti, ogni tanto riappare, e quando non appare sembra che la home si riassesti di un pixel".
  - One early panic at 10:05 with metal47 (photo): "SWEET EARLY 1: arm_init entered", then a data abort in current_percpu_base, far 0x228, no
    thread yet: a second fault, whose first is not shown; before the disk is read. The next try booted. Next kernel: show the first one.
  - Grain: all 65 frames with the smallest blur in the last 27 s were drawn at full size. What was left is the last frame of an animation, with no
    blur asked for: CoreAnimation puts the colours on the quarter-size copy ("Tds4 ... Tcim" in one pass) and draws it back; at 345.75 s it stayed
    for 250 ms. **air69** (tools/air/README.md) makes it sharp, keeps the narrowing blur over the home screen's last movement, and checks the
    way back to the screen. The movement was measured in Luca's video of round 87 against the clock, the camera hole and the battery: icons
    1.7 -> 0.7 -> 0 pixels in the first 80 ms of the smallest blur, then nothing: CoreAnimation's own copy lies where the sharp screen does
    (within 0.1 pixels).
  - Photos: `PXGMetalCompatibleImageByRedrawingCGImage` clamps the picture's size to `-[device limits]`, Metal's private table in
    `_MTLDevice._limits` (field names: the ivar's type in the iOS runtime headers), whose largest 2D texture was 0: metal2's `-initLimits` left it
    empty. `tools/metal2/sweet_limits.h` fills the zero fields with the device's own answers, by the names in the ivar's type; "limits:" lines in
    sweetmtl2.log. sweetexc v4's picture of ours was not the cure.
  - **No Mac at GitHub this morning** (three metal2 runs, 15 min each in the queue, "not acquired by Runner"): the same is in
    **sweetexc v5**, built on Linux, for Photos and its poster provider alone: it takes `-[_MTLDevice limits]` and fills the table as it is
    first asked for. With a metal2 that has the limits itself it finds them there and does nothing.
  - **Round 90 = metal47 + drop-air70** (drop-metal run 51558197179, zip a6891e08; 23 files as drop-air69, air 8da1a164 and sweetexc 70ce3406
    as built here; metal2 still that of run 51067833106, so no mtltest3d yet). To read: "air69:" and "air67 10s:" in sweetair.log;
    `grep -a sweetexc:` with MobileSlideShow ("the device's table of limits was empty: ...").
  - 09:53: **drop-air71** (drop-metal 51559501163, zip 6f05fb50; 25 files) = drop-air70 + mtltest3d, which has a workflow of its own now
    (mtltest3d.yml: four Mac images asked at once; macos-26-intel answered after 2.5 min, arm64 and macos-15-intel did not). It comes as
    /usr/local/bin/3d/mtltest: the driver on the phone gives a device to that name. Log: /var/tmp/sweetmtl3d.log.
- 24/12 11:00: **Our own logs keep the storage busy.** sweet-boot copied every log in /var/tmp to the outbox every 10 s for the whole boot:
  33.5 MB, nearly all of weeks ago (sweetdrm-*, sweetpanvk-*, sweetshot-*: OpenGL and first Metal days), ~11 GB an hour, 2 % of a CPU,
  each MB with the storage locked, and the newest files at the end of the alphabet cut off. `tools/sweetboot/outbox.h`: files written to in
  the last two days, 16 MB at most, only the 256 KB pieces that changed, every 30 s, behind the interface's I/O (setiopolicy_np). Tried
  on a computer (ASAN, TSAN; 150 random changes against a fresh copy; the whole program in a chroot with real drops). Built on Linux
  (sbar.yml); it installs itself by running first (`sweet-boot.new --install`): one that iOS does not start could not end the dropbox.
  - **mtltest3d** (tools/metal2, drop-metal `air_tests=3d`): no app can be installed on the phone yet, so what a 3D program asks of the apps'
    driver is tried by a program of ours: 18 small pictures with known results (depth, shadows, stencil, mipmaps, ASTC, multisampling, instances,
    indirect draws, argument buffers, ...) and a scene at the screen's size, 1,203 draws a frame. Once for each build, a minute after Metal is up;
    /var/tmp/sweetmtl3d.log and .ppm. Known before it runs: metal2 has no argument encoder.
- 24/12 11:35: **Round 90's result** (metal47 + drop-air71, second boot, fetch93-2). Luca: "l'ho usato un po', alcune volte vedo lagghini per il
  resto ok, lo vedo ancora spostarsi ma niente sfumatura/sgratinato"; Photos opens (screenshots with it), and ended once as it was opened again.
  - **The home screen's shift was ours** (air69). QuartzCore's vertex stages compute `texcoord = vertex.texcoord * texmat.xy + texmat.zw`
    (HakiOS tools/metal/metal_drv_test.m names buffer 3 "texmat"; the same line is in QuartzCore's own GL shader text); air69 read the vertices
    alone and laid the backdrop 4 pixels aside until it went. **air70** (tools/air/README.md): a texture matrix of ours, pixel for pixel, and
    what CoreAnimation shrinks the backdrop by (0.39 % in the first frame of the smallest blur) goes to nothing in some four frames. The bench had
    air69's mistake in it too; it now makes vertices and matrix as they are on the phone, and shows air69's 4 pixels.
  - **assetsd ended once at boot by our own sweetexc**: its thread that read the signature's permissions raced the program's start
    (SecTaskCopyValueForEntitlement). **v6** asks nothing any more.
  - Photos: three times it was closed by hand (its card swiped up); a fourth one had opened, was left for the home screen after 1-2 s and was
    gone soon after, with no crash in any log. Kernel 0224 will say who ends a program, and how.
  - Lag by hand: 762 of 21,900 refreshes missed: GPU late 457, swap late 305. In those seconds the GPU works 850-995 ms of 1000, 5-7 passes of the
    whole screen a frame, some of 8-13 ms. **air71** writes down what is drawn in such a frame. And 950 MHz by the halved divider (0201, asked
    for by Luca) has been switched off since round 60 (`sweetgpupd2=0`) and never tried: next payload.
  - mtltest3d waited for sweetaccel-d, which the phone does not start any more: it waits for SpringBoard now (drop-air72, drop-metal 51562297158,
    26 files; 26 is the new measure of a whole drop).
- 24/12 12:00: **Round 91 = payload-metal48-750sb + drop-air73** (/mnt/project-files/giro91; drop-metal 51567970750, zip d54c4f53, 26 files as
  drop-air72; air-linux 51567074959, library 29b1ac98 as built here; sweetexc v6 59b2c291).
  - **metal48** (sha 0dc82560, kernel a8bae6df, built in the container; boot-args as metal47 without `sweetgpupd2=0`): 0223 + 0224 + 950 MHz.
    **metal48b** (f6bf414a) = the same kernel at 900 MHz, the first way back; then metal47.
  - **0223, the storage serves the interface first** (bsd/dev/sweet_ufs.c): the interface's threads (priority 46 and more) go before the others,
    who give the card back after each 256 KB and step aside for 10 ms at most; the driver sleeps for most of the time the card is known to take
    (it spun, lock held). As mq-deadline with priorities and blk-mq's hybrid polling in Linux. Bench with a made-up card (giro91/banco-memoria):
    reads of the interface beside heavy I/O 19.9 -> 3.7 ms, 60.5 -> 15.9 at worst. "SWEET EMMC: ... (0223)" every 10 s. Off: `ufsfirst=0`.
  - **0224**: "SWEET LATE N.M:" the way back from a late swap (osfmk/kern/sweet_late.h: a ring of the scheduler's events, followed from the thread that
    swapped to who woke it, and so on; times in us, "cN" the CPUs as a mask, places as pc<lr of the program); bench with known schedules in
    giro91/banco-ritardi. "SWEET END: name[pid]: ..." how each program ends and who ended it. "SWEET EARLY FIRST FAULT" on the screen. Off: `sweetlate=0`.
  - To read: "SWEET GPUCLK: ... (0201)" (950 counted?), errors of the GPU; "air71: frame" beside "SWEET MALI: chain" by their times; "SWEET LATE";
    "SWEET END: MobileSlideShow"; "air70:" lines; sweetmtl3d.log (from drop-air72 or this one).
- 24/12 12:07: **Round 91's result** (fetch95, log-area95, a video; first boot of the drop). metal48 went back to the phone's start in the first seconds
  of its first boot, the second went well.
  - **950 MHz**: "CON1 0x811244ec written, reads 0x821fa762: not taken (0201)". The chip refuses the halved divider as it refused the plain step. 900 MHz
    it is; `sweetgpupd2=0` again from metal49 on.
  - 0223 works (the interface waits 1.3 ms in 10 s for the storage; 20 ms at worst). No panic, no GPU fault.
  - Script: 2,873 pictures, 20 refreshes missed (0.7 %). By hand, short: 9 of 285. Before the script, with first-time work: 52 of 689.
  - **The home's shift**: air70's belief about the border was wrong, and the bench had the same one. README of tools/air, air72.
  - **Late pictures**: 24 places in "SWEET LATE" are close() in our own log (air73). Others: pipelines made for the first time (20 to 36 ms).
  - mtltest3d ended at its first line, signal 13: the driver prints into the pipe of sweetroot, which is gone by then. Its output now goes to
    /var/tmp/sweetmtl3d-err.log.
  - **SSPM_reboot** (`getprop ro.boot.bootreason`, Luca): in MediaTek's LK this is wdt_status bit 0x400, which the preloader sets from TOPRGU STATUS bit 16
    or from bit 0 of NONRST_REG2 (github.com/svoboda18/lk, app/mt_boot; svoboda18/preloader, wdt_v2.c). HW watchdog, SPM and heat are looked at first
    and were not set. On lamu the low four bits of that register are also the reboot mode (live.dts, reboot-mode, 1 = charger), so the word may
    say less than it seems: `getprop persist.sys.boot.reason.history` after some normal ends of iOS will tell. **0225** takes the SSPM out of the list
    of who may ask for a reset (REQ_MODE bit 16; heat stays) and says the unit's registers: "SWEET RGU". Off: `sweetrgu=0`.
  - **Heavy frames** (air71's lines, 39 of them): 10.5 screens drawn in each; the screen's pass begins with five opaque fills of the whole screen, one
    over the other. **air75** makes them the pass's clear (README of tools/air).
- 24/12 13:20: **Round 92 handed over = payload-metal49-750sb + drop-air76** (= drop-air75 with a new metal2; drop-metal run 51583155025, zip 1c964309, 26 files; /mnt/project-files/giro92; kernel 81c800a4, payload c8a446d7: 0223 + 0224 + 0225, 900 MHz,
  boot-args of metal48b; air72, air73, air74, air75, the 3D test again). The Metal side is new too (air-metal.yml, Xcode 26.0.1 on macos-26-intel).
  - The new metal2 (run 51579134162, the first by Xcode 26.0.1, on macos-26-intel: the macos-15 images do not answer): Metal's table of limits in the driver itself
    (sweet_limits.h; until now sweetexc filled it for Photos only). Its shadow shader, which every picture passes through on its way to the panel, was put
    through the air translator here before the handover: same meaning as the source; against the phone's old file only the hashes and Xcode's version and triple
    (air64_v25) differ. drop-metal prints it as text from now on.
  - Read: "SWEET RGU"; "SWEET LATE" (close() gone from the drawing thread?); "air72:"; "air65 10s: ... fills ... (air75)" and "air75: ... is not looked at";
    "air71:" ("#": hides what is below); sweetmtl3d.log and sweetmtl3d-err.log; "SWEET END: MobileSlideShow".
- 24/12 13:59: **Round 92's result** (fetch96, log-area96): the home no longer shifts, Photos opens and closes, no lag seen; it lagged for the 30 s of our
  3D test. Script 4 of 11,511 refreshes missed (0.03 %); by hand 2,100 of ~20,900 without a new picture (CPU late 1,451, GPU late 649), most in
  Settings. No panic, no GPU fault, no SSPM reset. air75 never acted (CoreAnimation's fills do sums with the vertices' colour).
  - **3D test**: 17 ok, 3 WRONG (four samples never resolved, `drawPrimitives:indirectBuffer:` missing, no argument buffer encoder); the scene of 1,203
    draws at 7.4 frames a second, the processor 126.7 ms a frame (~105 us a draw), GPU time 0.0 (PanVK has no timestamps on the G52).
- 24/12 14:06: **the user's choice (card): "Prima il 3D, poi iOS 27"**: the apps' 3D on iOS 16 first, then iOS 27, then the hardware (Wi-Fi, audio, battery) there,
  once. This takes the place of the order of 23/11. 14:20: Android and the partitions stay as they are for now; a new partitioning (it wipes Android's
  data) only with the user's yes.
- 24/12 15:30: **metal50, for the 3D test's results** (tools/metal2, its README):
  - **metal2vulkan moved from 720ef1ce to 779eb522b (20/11)**, the last commit with the runtime that adapts itself to the GPU (after it: features PanVK has
    not got on the G52). On a computer (llvmpipe, 1,200 draws): 26.7 ms a frame to 2.1 ms, the same picture; over PanVK 26.2.7 on a make-believe G52 1.4 us
    of PanVK a draw. Patches 0002, 0006, 0100 moved, 0103 new (without it the runtime does not compile for iOS).
  - The missing calls: resolve textures, argument encoders, indirect draws, arrays of viewports and scissors, reflection, swizzled views, passes encoded in
    parts (parallel encoder: each part keeps its calls, made in order on one encoder at the end), `newLibraryWithSource:` through MTLCompiler.framework's
    request 13 (never proven on iOS 16: the 3D test tries it in a process of its own), GPU times from the host's clock. The glue for reflection, patches and
    the compiler is AdrenoMetal's (c9ebd2f, MIT). Tessellation says it is not supported: PanVK has none.
  - **PanVK** (patch-panvk.py 3m to 3o): descriptor tables filled by the processor instead of a GPU job, update-after-bind on Bifrost, linear images over
    host pages at the caller's pitch, so an app's screen (rows of 3072 bytes) is drawn in place instead of through a copy each frame. Off, one by one:
    `/var/sweet/panvk.env` with SWEET_GPU_DESC=1, SWEET_NO_UAB=1, SWEET_NO_HOSTPITCH=1.
  - **Built on Linux**: PanVK (panvk-linux.yml, 5 minutes, same bytes twice) and metal2's bridge (metal2-bridge.sh, a job of metal2.yml, kept while it does
    not change). The Mac only compiles the Objective-C++ and the shaders. The first metal50 by a Mac alone: run 51600992962 (fa307b3).
  - The PanVK on the phone until now is panvk-ios run 47640371109 (6/12, drop-air8 to drop-air11). To go back: a drop with that run and metal2 51579134162.
- 24/12 15:30: **air77** (air-linux run 51603153074): what colour a fill gives is worked out by the processor from both stages' code, so CoreAnimation's own
  full-screen fills can become the pass's clear. Bench as air75's, with harder shaders too: same pictures. The phone has to say.
- 24/12 15:50: **Round 93 handed over = drop-air78** (drop-metal run 51607370198, zip e6da7d09, 27 files) with the payload already on the phone
  (metal49). air77, metal50 (metal2 run 51605866835, macos-26, the bridge from Linux), PanVK from Linux (panvk-linux run 51601769730), the same sbar. Its shadow
  shader is byte for byte the one of drop-air76. drop-air77 (51607127724) had the 3D test under a name metal.allow does not know: not handed over.
  - **Way back = drop-air76b** (run 51607401868, zip 1400eb77): drop-air76 with the PanVK of 6/12 beside it, so that both libraries go back.
  - Read, on the second boot: sweetmtl3d.log (24 results with the scene's rate; "an app's screen": ms a frame; the source's own process at the end),
    "native-metal: ...: not supported", "metal50:", "air75: ... is not looked at: its fragment stage: ...", "fills left to the clear"; start-up times of
    the apps with a cold and a warm cache.
- 24/12 16:02 and 16:08: **round 93 observed** (Luca's air+fetch971/972 + log-area971/972; metal49 + drop-air78):
  - First boot: the 3D test **24 of 24 ok**, a shader from its source too (436 ms). The scene (1,203 draws, 51,170 triangles) 9.4 frames a second:
    CPU 37.5 ms, **GPU 105.7 ms** at 900 MHz: the GPU was the limit there. One GPU hang of 2 s, seen as a stop.
  - Second boot, "meno fluido", the grain again on the way home: **the GPU ran at 364 MHz for the whole boot**. Android had left it at 299 MHz (MFGPLL CON1
    0x3170000, /8, VGPU 612 mV) although start-ios.sh had asked for the first OPP; 0136 parked it on syspll_d3 and 0195 did not go on. ~140 refreshes missed
    every 10 s, "GPU late". Seen once before, on 05/12. That the grain came from that is a guess.
  - air77 did nothing on the phone: panfrost's shaders keep their inputs as variables there (`store_deref`), the bench had them lowered.
  - MobileSMS ended with `-[NBLibrary externFunctionNames]: unrecognized selector`. tccd (pid 36) ended once by signal 10; contextstored says "optimistic
    locking failure": not looked into.
- 24/12 16:09: **tools/start-ios.sh checks the GPU** (8128047): the first OPP asked again every second, up to 12 times, until
  /proc/gpufreqv2/gpufreq_status says 780 MHz or more three times in a row; otherwise iOS is not started and the reason (limit_table) is printed.
- 24/12: **why indexed 3D was slow, and the 2 s hang.** metal2vulkan draws a Metal indexed draw as indirect ones, two for one, one of them with no index.
  PanVK 26.2.7 sends an indexed draw through compute jobs that look for the smallest and largest index, over the whole 8-128 MB block the buffer sits in: 6 GPU jobs a
  draw. And libpan's helper makes a vertex count of 0xffff0002 out of a draw of no index: the vertex job writes ~4 GB past its buffer, MMU fault, 2 s. Still so
  in Mesa 26.3.2 (src/panfrost/libpan/draw_helper.cl).
- 24/12 16:43: **PanVK 3p + metal52 + air78** (cd6e446), and metal51 (84f3b4e):
  - 3p (tools/panvk-ios/patch-panvk.py): the processor finds the smallest and largest index and the draw is 2 jobs, as in Mesa's GLES. Only of buffers that metal2
    names (dlsym `sweet_panvk_*`) and for which the bytes are known: a Shared buffer's indices are looked at again at the commit until they were the same (Metal
    lets a program write until then), a Private one's are measured once and remembered. Everything else goes the GPU's way, with the search cut to the draw and
    the draw of nothing put right. Off: SWEET_HOST_INDICES=0 in /var/sweet/panvk.env.
  - metal52 (tools/metal2/README.md): names the buffers, says which ones the GPU writes, two more tests of the 3D program ("indices written after the draw is
    encoded", "indices a blit writes") and the line "draws' indices so far". metal51: missing calls answered, Core Image's kernels, Messages.
  - air78: the fills looked at on a copy of the shader with its variables lowered. Bench: 374 and 227 fills made the pass's clear, at most 1 of 255 apart.
  - On the computer 72,000 draws of the scene, the same pictures; nothing of this has been on the phone.
- 24/12 16:50: **kernel 0226** (payload-metal50-750sb, sha256 95db4d7c, built on Linux; /mnt/project-files/giro94): Android's own 823 MHz made here when Android left the
  GPU lower (voltages 38/56 first, the GPU on syspll_d3 meanwhile, CON1 0x21fa762 read back, the clock counted), then 0195-0200 to 900 as always; "(0226)" in the
  log; off: sweetgpulow=0. And a chain that stands on an MMU fault ends after 3 ms instead of 2 s (sweetmalifault=US, 0 = as before). Boot-args unchanged.
  Bench of the first part: nine made-up starts, no voltage under what the clock wants, never written with the GPU on the PLL.
- 24/12: **iOS 27's kernel for lamu, started** (xnu27/, its README.md; workflow xnu27.yml): Scion-Project/xnu (12377) + scion-kernel's files + lamu.patch, on a GitHub
  Mac without a Kernel Debug Kit. First run that got a Mac: 51613510083, stopped at a patch of darwin-xnu-build's build.sh (corrected in 960f4b1). Nothing compiled yet.
  - Found on the way: lamu's counter runs at 13 MHz while iOS 27's Swift runtime and audio take 24 MHz for granted (scion-kernel tools/ios27/speed/swift-timebase.py,
    audio-timebase.py). github.com/oosexgang/xnu-kernel-mtk-helio, branch ios27, is an iOS 27.2 kernel for this very chip (MT6768) with Wi-Fi, Bluetooth, battery and camera drivers.
  - An idea to look at, not tried: iOS 27's volume as a file in Android's userdata (scion-kernel docs/no-wipe-filevol.md), beside iOS 16.
- 24/12 16:58: **Round 94 handed over = payload-metal50-750sb + drop-air79** (drop-metal run 51619157035, zip d7264edf, 27 files as drop-air78): air78 (air-linux
  51617472862), metal51 + metal52 (metal2 51617472906, macos-26), PanVK 3p (panvk-linux 51617472844), the same sbar (51567074978); the shadow shader and root.cmd as
  drop-air78's. start-ios.sh starts metal50 and newer even when Android keeps the GPU low, so that 0226 is seen at work.
  - **Way back**: payload-metal49-750sb with the same drop, or drop-air78 (51607370198), drop-air76b (51607401868).
  - Read, on the second boot: "(0226)"; sweetmtl3d.log (first boot): the scene's rate against 9.4, "draws' indices so far", "indices written after the draw is encoded",
    "indices a blit writes", the Core Image results; "I indices:" in metal2's log; "fills ... left to the clear" (air78); MobileSMS in "SWEET END"; no "did not end in".
  - tccd's end in fetch972: "Data/Stack execution not permitted: tccd[pid 36] at virtual address 0x226cbc000", a page of the shared cache's data; only that once in all
    the logs kept. Not looked into.
- 24/12 17:45: **iOS 27's kernel, first whole compile** (xnu27 run 51619459947, macos-26-intel, 29 min): everything compiled but four files of ours (kmem_alloc_contig
  and KMA_* are in vm_kern_xnu.h there, SweetHID's touch() has a fifth argument, sweet_ufs_rootdev had no prototype). Corrected in the commit "first compile errors corrected", with the
  choice of the fast cores (sweetfast) switched on for lamu (it was the S7's only). A failed build now goes again one file at a time, so that the errors can be read.
  Runs 51626072880 (macos-26-intel), 51627439633 (macos-26), 51627442766 (macos-15-intel) are in the queue. Nothing linked yet.
- 24/12 17:45: **iOS 27's volume as a file in Android's userdata**: tools/iosfile (README.md), tools/payload-map.py, sweet_ufs.c in xnu27/lamu.patch. Tried only on a computer:
  f2fs on dm-crypt in QEMU, and the kernel's part against made-up cards. Raw writes to userdata need the user's yes first (asked: not yet). To ask for on the phone, harmless:
  `iosfile look`, `iosfile test`.
- 24/12 20:20: **iOS 27 starts in QEMU** (observed; the kernel of xnu27 run 51631443222, 5 minutes on one emulated Cortex-A55):
  - First linked kernel: run 51628825982. Its first start found one bug: the early console's block was mapped in another L1 entry than the kernel
    (sweet_early_map_final's assertion); it lies above the low globals now (0a1bc57).
  - The card can be a file of the computer (sweet_ufs.c over Arm semihosting; mkadt.py --qemu --card FILE, qemu-sweet.py --card): GPT, partition "ios27", HFS+, the log at its end.
  - The root, made whole on Linux from Apple's 24A446 for the iPhone12,1 (nothing of it in git): images decrypted and mounted with apfs-fuse; tools/ios27/stage.py
    (files, 4.2 GB; apfs-fuse gives an I/O error now and then: tried again, and every copy compared once more with a new mount); scion-kernel's cache pipeline for the A55
    (MIT-0; every word that the A55 doesn't know, by an oracle of LLVM's assembler over 40,301 words; counter 13 MHz; no LSE step: the A55 has them), "FAILS 0";
    tools/ios27/tune.sh (arm64e programs as arm64, launchd's jobs, Italian); tools/ios27/mkhfs.py (own writer of journaled HFS+ with a GPT; fsck.hfsplus: OK) in 17 s.
  - What starts: launchd, its boot tasks, 100 programs in the first minute; backboardd opens the display and sends swaps of 828x1844 drawn by the CPU; PosterBoard,
    installd, the data migrator. Ends so far: chronod once (signal 6). No SIGILL seen, no panic.
  - Next: a kernel that takes QEMU's core numbers (SWEET_AFF0_CORES for lamu), 4 cores (qemu-sweet.py --cpus 4: cores start at EL2, PSCI by SMC), run 51650115238.
- 24/12 21:05: **iOS 27 in QEMU shows its Lock Screen** (observed, 24A446, drawn by the CPU): "Gio 1 gen 01:10", in Italian, with one core (kernel of run 51631443222)
  and with four (run 51650115238: "4/4 CPUs initialized"). Not on the phone yet.
  - What it took after the first pictures: no data migration (com.apple.migration.plist's LastSystemVersion: it held the Apple logo for minutes); five words of the
    shared cache that touch what this phone lacks (scion-kernel's s9/patches-24A446.txt); audiomxd's Bluetooth plug-in off.
  - It comes at about 9.5 minutes of the guest's clock with one core as with four: something waits for a fixed time. Not found yet; tools/ios27/guestps.py is for that: the
    stacks of every program out of the guest's memory (structures' layout from the kernel's dSYM), with nothing running in the guest for it.
  - Programs that end: chronod once (asks for the display before backboardd has it, starts again); passd and biomed at every start, for want of files of FinanceKit and
    IntelligencePlatformCore that stage.py left out. **stage.py now takes nearly all of iOS** (the phone has 24 GB for it): 10 GB instead of 4.
  - For the phone: `iosfile get` (the kernel's log and iOS's crash reports out of the volume, from Android, with what the journal still holds) and `iosfile drop` + tools/ios27/drop
    (new files from Android, put in place by a boot task before the first daemon: no second start, no new volume). get: compared with hfsget.py on a volume left in the middle
    of a run, 759 files equal. drop: not tried yet.
  - Kernel with the picture scaled to the panel (828x1844 to 720x1604, bilinear) and the finger for QEMU: compiles (run 51655888547), its artifact was on a host this
    environment cannot reach; again as run 51657762669.
- 24/12 21:50: **iOS 27 in QEMU: Home Screen, Settings and most apps open** (observed; kernel run 51657762669, 4 cores, the whole root: 16 GB in use of 24,000 MiB; drawn
  by the CPU at 828x1844, scaled to 720x1604; the finger from finger.py). Not on the phone yet.
  - Opened: Settings (General, Battery), Phone, Messages, Mail, Safari (start page), Photos, Calendar, Notes, Clock, Music, Health, Wallet, App Store (loading), pages of the
    Home Screen. No program of iOS's own ended in 25 minutes but chronod (once, at the start) and the voices' extensions ("extension check-in timeout": too slow in QEMU).
  - **The slow start is work, not a wait**: guestps.py --cpu says all four cores are busy for ten minutes. lsd registers every app (LaunchServices' database), containermanagerd
    makes their containers, iconservicesagent draws the icons: once. **Second start: the Lock Screen after 2 minutes** (killed without a shutdown: the journal is played back).
    The icons are drawn again at the second start (not looked into; the clock went from 1970 to 2026 in between).
  - The dock, the widgets and the search button are solid white and the icons have no names: the CPU's renderer has no glass (scion-kernel saw the same on the Pixel). For the GPU.
  - sweet-drop works: three files put in place by the boot task, from a package that `drop` wrote into the volume. launchd panics unless a boot task's signature has the
    identity com.apple. and its name (fixed in tune.sh).
  - sweetepoch=SECONDS gives the clock ("Gio 24 dic 21:39"); `iosfile put` writes Android's time into the payload.
  - The kernel with an empty list of runs stops where it should: "IOFindBSDRoot: SWEET UFS root ufsroot0 unavailable: 22". A payload like that is a first try for the phone that
    writes nothing: it says whether the cores, the panel and the card work with this kernel.
- 24/12 22:25: **iOS 27's volume without carrying it about** (observed on the computer): tools/ios27/fromapple. The phone downloads Apple's restore image itself and follows a
  recipe of 99 MB: 15,310 MiB put together in 75 s, all sums right. The recipe is of a *cold* volume (never started: 207 MB in none of Apple's disks, half of it the catalog);
  one that had started twice needed 393 MB. Cause of a first 1.4 GB: the shared cache's linkedit (676 MB) is stored compressed in the system cryptex, LZBITMAP (decmpfs type
  14), and the reader did not see it, since a sealed volume's tree counts its nodes from the root (apfs-fuse's BTree.cpp says so). The arm64 program reads the image under
  qemu-aarch64; not tried in Android. A connection that stalls is given up after 20 s and asked again. The recipe holds some of Apple's bytes and the disks' keys: not for git.
- 24/12 22:25: 0226 is in xnu27/lamu.patch; run 51667125406 dispatched.
- 24/12 22:25: **Metal on iOS 27: mali-metal** (Scion-Project/scion-kernel, MIT: a native Metal driver over Mesa 26.2.6's Panfrost libraries, no metal2vulkan, no PanVK; on by
  default for every process on the Galaxy S9's iOS 27). Written for Bifrost v6 (G72); ours is v7 (G52 r1, GPU_ID 0x74021000). Built here for v7 in /tmp/ios27/mm: what differs
  between the two in PanVK and Gallium was gone through one by one (varyings' formats, forward pixel kill, RGB1 in the blend unit, AFBC's channel order, the depth load's
  mode, warps of 8). Of its 20,723 host checks (every chain through Mesa's pandecode) 23 fail, all where the test expects v6's own values. Nothing has run on a GPU yet.
- 24/12 23:10: **iOS 27 draws through our Metal driver in QEMU** (observed; no GPU there: a made-up Mali-G52 takes every chain and draws nothing, so the screen stays black
  by design). backboardd, SpringBoard, cameracaptured and mtl27test load SweetMTLDriver.bundle and mali-metal, compile iOS 27's shaders (Liquid Glass's too) in the process,
  191 binaries kept in m2v-cache, and send their frames. **Nothing of it has run on a GPU yet.**
  - What was missing: (1) IOAcceleratorES only came with the GPU: boot-arg `sweetmali=4` starts it alone (36c97e8); (2) dyld refused the arm64 plug-in in arm64e programs unless
    a library was inserted: every program is now told `ptrauth_disabled=1`, no core here has PAC (2b350c5; Scion's 0324 is the source of the idea). Kernel run 51672705722.
  - tools/ios27/metal: scion.sh (Scion's tree at the pinned commit + scion-v7.patch), mesa-ios.sh, mali-dylib.sh (libmali_metal.dylib, mmtest, mmcheck, all on Linux),
    frontend-mac.sh by metal27.yml (run 51670130186), install.sh, drm/ (mali-metal's libdrm over SweetMali). Host checks: all 20,732 pass with v7's values.
  - The driver's watchdog (5 s without progress ends the process with status 70) went off three times while QEMU's four cores were full: MM_WATCHDOG_S=30 in mtl2-env.
  - Coverage by mm-pipelines (host, assertions on): QuartzCore 249/249 functions, RenderBox 109/109; MPSImage's kernels 1727 of 1836, CMImaging's 107 of 209 (46 of the refused are
    tile shaders nobody asks for here). **Three bugs of Mesa's Bifrost compiler** came out of it, in 26.2.6 and 26.2.7: 67 kernels stopped on an assertion, in a release build they
    are wrong code. tools/panvk-ios/bifrost-atomics-and-swizzles.patch says which; it is in PanVK too (3q, ea776e9, panvk-linux run 51675278143).
  - Next: mmtest on the phone's GPU **under iOS 16** (it needs only SweetMali; mmcheck runs its 14 tests once and writes /var/tmp/malitest-mm.log), in the next drop.
- 24/12 23:15: **Round 95 handed over, in place of 94** (Luca had not run it yet) = payload-metal50-750sb + **drop-air80** (/mnt/project-files/giro95/drop-air80.zip,
  sha256 f4992d8e, 29 files): drop-air79 with PanVK 3q (drop-metal run 51676086591, panvk-linux 51675278143, the other runs as before) + usr/local/bin/mmtest and mmcheck,
  put in by hand, and three lines at the end of root.cmd. To read, besides round 94's: malitest-mm.log, "MMCHECK: X of 14 ok". Also offered: payload-ios27-prova.bin
  (iOS 27's kernel of run 51657762669, writes nothing, a photo of where it stops). mali-metal's host checks run again with the corrected Mesa: all pass.
- 24/12 23:50: **iOS 27's Metal, what the apps asked for and did not get** (QEMU run m7 of 21:02 UTC, home, Settings, Photos, Maps, Safari, Music; journals in /tmp/i27/m5x, Apple's, not for git).
  Six causes, all corrected in tools/ios27/metal/scion-v7.patch and tried on the host with the same journals (p276: 137 pipelines of iconservicesagent, all made; 5 of them had been refused in the run):
  - pipelines without a fragment function, bicubic samplers (8941fe2);
  - a linked function called by its `specializedName`, with function constants and program-scope variables of its own (the icons' `clampedPlusL_v1` as `custom_blend`);
  - RenderBox's visible functions for Liquid Glass (glassBackground_v1, glassForeground_v1, displacementMap_v1, distanceGradient_v1, clampToEdges_v1): a local that holds a texture and
    ten floats written at a run-time index. The numbers of such a local now live in scratch, the texture in the translator's slot; the loop unrolls and no scratch is left in the program.
    All 12 visible functions compile. A slot also kept only the last value translated of a member stored under a branch: such locals take the same road now;
  - uber_fragment (what RenderBox draws with while a special pipeline compiles): 15 samplers of its own of 6 states, the last at index 16. One index a state now;
  - **a fourth bug of Mesa's Bifrost compiler**, 26.2.6 and 26.2.7: a 16-bit `m.yz` read as `m.wz` (filter_color_fragment, a half matrix): tools/panvk-ios/bifrost-late-alu-width.patch, in
    PanVK too (3r). By reading, Mesa 25.0.7 (air, iOS 16's backboardd) makes scalars first and does not get there; metal2's apps on iOS 16 can. No report of it upstream found.
  Host checks after it: all 20,776 pass. Left: the camera's tile shader and two of its kernels.
- 25/12 00:00: **data that steps by instances** (what 3D games draw their repeated objects with).
  - iOS 27's mali-metal took only data by vertex, 4 buffers and 8 attributes. Now: constant, by vertex and by instance at any rate, from any first instance, 16 buffers, 16
    attributes (tools/ios27/metal/scion-v7.patch). Records as Gallium's panfrost_emit_vertex_data and docs/drivers/panfrost/instancing.rst. New host checks work out, from the records, the
    byte each vertex of each instance reads: 20,816 of 20,816 pass. mmtest's `features` has a picture of it for the phone's GPU (in the next drop; drop-air80's mmtest has not got it).
  - **PanVK 3s** (patch-panvk.py): the hardware adds a draw's first vertex after the division by the divisor, so in a draw that begins at vertex 100 instance n read element n + 100. Gallium
    takes it off ("per-instance data needs to be offset in response to a delayed start", pan_cmdstream.c); PanVK for the Job Manager does not, 26.3.2 included. By reading only: the
    proof is mtltest3d's new test ("data by instance, a later first vertex", two results), on the phone. Affects metal2's apps on iOS 16.
  - PanVK 3r + earlier: panvk-linux run 51680069130 (4f6dcb4) is good; 3s needs a new run.
  - QEMU run m8 (22:40 UTC, dylib of 22:39): the icons' pipelines that m7 refused are made; refused so far only the camera's tile shader.
- 25/12 00:20: **run m8 read** (QEMU, k5 = xnu27 run 51672705722, dylib of 22:39 with the six corrections of 23:50): 13 apps opened (Photos, Maps, Safari, Music, Settings, App Store,
  Health, Wallet, Calendar, Notes, Clock, Phone, Messages). In the Metal driver's log nothing is refused any more but the camera's tile shader. What the log and the kernel's ends show:
  - the wallpaper (MercuryPosterExtension) was ended by our driver's own watchdog (exit 70): iOS had suspended it in the middle of a wait, and the time of the pause was counted as a hang.
    The same would have happened to any app put in the background, or with the phone asleep. The watchdog counts now only the time the process runs in (slices of 0.1 s); test: a process
    stopped for 1.5 s with a bound of 0.7 s ends 3 times of 3 with the old code, never with the new; 20,818 checks pass;
  - iconservicesagent, which draws the icons, was ended by jetsam at 15 MB each time it had nothing left to do (JETSAM_REASON_MEMORY_PERPROCESSLIMIT): Apple's limit, but with our driver
    the shader compiler and the buffers are inside the process. tune.py now adds 128 MB to each limit of com.apple.jetsamproperties.N104.plist (the phone has 8 GB, the iPhone 11 4);
  - chronod ends once at the start (CADisplay finds no display yet) and is started again: the slow QEMU, nothing to correct for now;
  - the driver's log grew without end: sweet-drop starts a new one past 8 MB, before anything draws.
  PanVK 3s built: panvk-linux run 51681834867, metal2 run 51681834987 (530a0ca).
- 25/12 01:15: **two more faults in Mesa's Bifrost compiler, in PanVK (metal2, iOS 16) and in iOS 27's driver** (tools/panvk-ios/bifrost-atomics-and-swizzles.patch, 3t). Found by writing a
  wider test, mm_half_cs; Mesa 26.3.2 has both (bi_opt_copy_prop.c is the same file):
  - the copy propagation asks for each source alone whether a swizzle fits, so it folded back what 3q had taken apart (`IADD.v2s16 a.h10, b.h00`, which has no encoding: a release build
    packs something else). All pairs of swizzles of all instructions tried against the packer (a small program around bi_packer.c): IADD/ISUB.v2 are the only ones the compiler can make;
  - it folded a word that repeats a half (`SWZ.v2i16 x.h00`) into the second source of IADD.s32/u32 or ISUB, where .h00 means "the low half, extended": `a + as_type<uint>(x.xx)` came out
    as `a + int(x.x)`. Seen in the compiler's own listing before, gone after.
  Air's Mesa (25.0.7) has no such pass. 20,816 checks pass.
  - **mmtest more** (mali-metal/mmtest/more.c, ten groups, 57 checks): threadgroup memory, 16-bit sums, atomics and the values they return, kernels that sample and write textures, 16 blends on
    BGRA8 and RGBA16Float, 4x MSAA, addressing/linear/levels, cube faces, 3D, indices/restart/base vertex, points, clip distances, vertex textures, linked functions, a function's own
    sampler, scissor, 28 colour formats (XR too), copies, mipmaps, array slices. Against the CPU's values, for the G05's GPU; mmcheck runs each group in a process of its own (24 tests now). Here
    only the encoding is checked (the fake GPU draws nothing), so the expected values themselves are new: a "WRONG" has to be read before it is believed.
  - the shader cache's names hold the build now: shaders that a faulty compiler had made stayed in use after the driver was replaced (they were named by GPU and source only).
  - drop-air81 (drop-metal run 51689032921 = drop-air80 + PanVK 3r + 3s, mtltest3d 51681834865) was built and not handed over: 3t takes its place in the next one.
  - What the driver still refuses that games use: occlusion queries, a cube's face or a 3D texture's slice as a target, depth attachments with slices. Next.
- 25/12 01:30: **iOS 27's driver, what games ask and it refused** (tools/ios27/metal/scion-v7.patch):
  - **visibility results** (occlusion queries, Boolean and Counting): a DRAW names its counters (a 64-bit number for each shader core, in the pass's own memory, zero to begin with), a counted
    draw has its own RENDERER_STATE from Mesa's early-Z table "with a query", as Gallium does it; the sum goes into the application's buffer when the command buffer has finished, before
    anybody is told. A later pass of the same command buffer that reads the buffer with the GPU would not find it yet; a pass with a result buffer is never merged;
  - **slices as targets**: cube faces, planes of 3D textures, slices of depth arrays and depth cubes (cascaded shadows, point lights), any level; multisample resolves into slices;
  - **views of slices** (an array's slice as 2D, some as an array, six as a cube), blits from and to any slice, mipmaps of arrays and cubes. A 3D texture's mipmaps are still refused;
  - a fault of the original found on the way: two passes on two slices of one array, the second loading, could be made one pass on the first slice (MM_PASS_MERGE compared base, level, format).
  Host tests play the GPU: they write where the writeback descriptor says and read back with getBytes, for every face, level and plane. mmtest `more targets` (5 checks) and "what a draw
  covers, counted" are the phone's. Still refused: layered rendering, tile shaders, kernels that write arrays or 3D textures, a multisampled depth that is stored.
- 25/12 01:30: **run m9 read** (QEMU, cold card, dylib with the build in the cache's names): 17 apps opened one after the other, then Spotlight, Control Center, notifications, App Library, Today,
  the switcher. No refusal but the camera's. The shader cache on the volume: 230 files (1.1 MB) of u501, 150 (0.8 MB) of u276 -- the names hold GPU and build, so the final driver's own files
  made this way can go into the volume for the phone. backboardd was ended once by our watchdog (its queue still for 30 s while this computer was also compiling): do not compile during
  such a run, and give it MM_WATCHDOG_S=120 in QEMU.
- 25/12 01:30: archive.mesa3d.org did not answer GitHub's runner for 14 minutes (curl 28, panvk-linux run 51691494966); the workflows now give each try 30 s to connect and 3 minutes in all.
- 25/12 01:35: **kernels that write 3D textures and 2D arrays** (scion-v7.patch): the attribute record behind LEA_ATTR_TEX gets r_dimension and slice_stride (Mesa 26.2's
  pan_texture/panvk image records are the source of the layout); air.c lets those shapes through, cubes stay refused; the encoder still refuses 1D, multisampled and
  non-linear images. New shader mm_slicew_cs, test_slice_writes in test_array.c, one more check in `mmtest more targets`. Host: 21,298 checks passed, rc 0. Never run on a real GPU.
- 25/12 01:35: mmcheck can give a test two variables (`more targets` needs MM_DEPTH=1 and MM_VISIBLE=1). With the made-up GPU all 25 start and nothing is "not made"; test 2 (`probe`) needs
  the real device.
- 25/12 01:35: **drop-air82, TAKES drop-air80's PLACE IN ROUND 95** (payload-metal50-750sb and start-ios.sh unchanged): drop-metal run 51694145905 = air-linux 51617472862, sbar 51567074978,
  mtltest3d 51681834865, metal2 51617472906, panvk-linux 51693587187 (e15a393: 3r, 3s, 3t), then mmtest + mmcheck of this commit and three lines of root.cmd put in by hand. 29 files, the same list as
  drop-air81's. Against drop-air81 only libvulkan_panfrost.dylib, mmtest, mmcheck and root.cmd differ. sha256 bf9057c3e3925035de62d4dacc995b4610f03ec79fd24341cdeef48e3a7fbb43. Not booted yet.
  To read: "MMCHECK: X of 25 ok" in /var/tmp/malitest-mm.log; the values `more` expects are worked out by hand and were never compared with a real GPU, so a WRONG there may be the test's.
- 25/12 09:55 (UTC+1): **the start that hung on the text lines** (IMG_0837, first try of metal50 + drop-air82; the second try booted). Observed: the main thread in rtc_set_calendar at the PMIC
  wrapper (0x1000d000), the thread that writes the log and the touch's SPI2 stuck too, no panic, no reset until the user held the key. Guess: the chip's infra bus had no answer; the same first
  seconds as 24/12's `SSPM_reboot`. Kernel **0227** (xnu/patches/0227-a-start-that-stands-still.patch) is for the next one: the bus watch of the chip (0x10208000, "systracker") is left on if the
  loader left it on and its report is read in a panic; the TOPRGU watchdog (31 s) runs during the start and is let go after 2 minutes; the console's text goes into Android's ramoops console too, so
  after such a reset `adb shell cat /sys/fs/pstore/console-ramoops-0` (as root) says where it stood. Off: sweetbus=0, sweetbootwdt=0, sweetpstore=0. Sources: realme-kernel-opensource/
  realmeC3-narzo10A-narzo10-6i-kernel-source (systracker, clk-mt6768.c), Linux 6.6 fs/pstore/ram.c, ram_core.c and drivers/watchdog/mtk_wdt.c. Built: **payload-metal51-750sb** = metal50's device
  tree and boot-args + kernel 0227, sha256 803fd62a..., /mnt/project-files/giro97. Not booted yet.
- 25/12 10:20 (UTC+1): **ROUND 95's RESULT** (metal50 + drop-air82; fetches 99-1 and 99-2, both logs read whole):
  - first boot: mtltest3d 28 ok, 0 WRONG; the scene **23.9 frames a second** (9.4 before; CPU 41.3 ms, GPU 23.9 ms a frame: the CPU is the limit now); Core Image's process ended by signal 11.
    **iOS 27's driver on the real G52 for the first time: 23 of 25**. Scripted gestures: first picture after 99 ms, 171 of 2856 pictures late;
  - second boot: scripted gestures first picture after 96-98 ms, **17 of 3008 pictures late** (0.6 %; round 93: 737 of 575); GPU 900 MHz in all 178 lines. No app ended by itself (App Store,
    Settings, Photos closed by the user in the switcher). The user: no grain, Messages opens. Some pictures the CPU made late by hand in Settings and Photos are left.
- 25/12: **the two WRONG of iOS 27's driver were the driver's** (tools/ios27/metal/scion-v7.patch): a Depth16 bias was doubled (the hardware's unit is the buffer's own step already); textures of
  depth formats read alpha 0 instead of 1 (composed with r001 now, as PanVK does); BGR10_XR (554, 555) too. The phone's checksum 20a51dc5 comes out exactly with (d, 0, 0, 0) in place of
  (d, 0, 0, 1). Host: 21,306 checks passed. New test `mmtest scene` (mali-metal/mmtest/scene.c): mtltest3d's scene, the same 1203 draws a frame, on iOS 27's driver, for its frame rate beside
  iOS 16's; mmcheck has 26 tests now.
- 25/12: **why Core Image ended our test** (iOS 16.7.16's own CoreImage and Metal read with tools/ios27/csym.py; Apple's files stay in the container): Core Image asks
  `newLibraryWithDescriptorSPI:error:`, which ends in `newLibraryWithStitchedDescriptor:destinationBinaryArchive:error:`; our driver had only the public one, so Metal's own code took the
  functions' `libraryData` (nil in ours) for a C++ object. **metal53** answers all of them, tells what a stitchable function takes and returns (asked of Metal's own library class over the same
  bytes), and gives the compiler the arguments and macros Core Image wants for an app's own kernels. mtltest3d has a third test in a process of its own (a kernel from its source) and says where a crash was.
- 25/12: kernel 0227 carried to iOS 27's kernel (xnu27/lamu.patch): there a start that stands still or a panic before the storage is up would have left nothing but the screen.
- 25/12 10:33 (UTC+1): **iosfile on the phone** (Android, from the user): `look`: /data f2fs, 204474 MiB, 197492 free, on dm-58 over mmcblk0p52, first block 0x24f800; `test`: 256 MiB
  made in 7 runs, 448 blocks at 7 places written three times through the file and each time found changed on the card where the list says: **passed**, the file deleted. So iOS 27's volume
  can be a file there. Boot reasons kept by Android: three times "cold,powerkey" (08:51, 09:02 and 09:18 UTC): the hang of this morning was no reset, the user's key ended it.
- 25/12 10:45 (UTC+1): **round 96, the last one for iOS 16 (agreed with the user: from here on iOS 27)** = payload-metal51-750sb (sha 803fd62a, kernel 0227) + drop-air83 (sha 6b32e8fe, 29 files,
  the same list as drop-air82): drop-metal run 51764603244 = metal2 51763074323 (metal53, Core Image), mtltest3d 51763074336 (macos-15's job), air-linux 51617472862, sbar 51567074978,
  panvk-linux 51693587187; mmtest and mmcheck (26 tests, the last one mtltest3d's scene on iOS 27's driver) and three root.cmd lines by hand. The shadow's shader is byte for byte
  drop-air82's. To read: "MMCHECK: X of 26", the scene's fps against 23.9, "end of Core Image's process"; after a hang /sys/fs/pstore/console-ramoops-0.
- 25/12 10:45 (UTC+1): **iOS 27's display path on this phone**, found by reading (not run): the fork's SweetFramebuffer.cpp scales 828x1844 to 720x1604 with the CPU on LAMU and shows a swap at
  the next tick without waiting for the GPU's chains (only STARLTE does). iokit/Kernel/arm/SweetFramebufferLamu.h (in xnu27/lamu.patch) takes its place there: our iOS 16 framebuffer
  (0140-0216: presenter thread, GPU wait, three panel frames switched in the blanking, vsync locked to the panel, frame info) with iOS 27's needs (sfr_normalise, the record's fields 0x48
  further in, IOMFBNumLayers, IOMFBDisplayRefresh, default surface of the presented size, sweet_bl_backboardd_gone). sweetmali=4 (QEMU): the overlay engine is not touched. Checked with
  iOS 16's headers only (clang -fsyntax-only); xnu27 run to follow. The other half, the driver drawing the scaled frame, is not written yet: until then the CPU scales, now after the GPU.
- 25/12: source for Wi-Fi, later: github.com/efremmanac-prog/xnu-kernel-mtk-helio-coful (four files over oosexgang/xnu-kernel-mtk-helio, for the Moto G31: the same MT6768 and MT6631; its author
  says that Wi-Fi works there). From the user.
- 25/12 11:15 (UTC+1): **ROUND 96's FIRST BOOT** (fetch100, log-area100; the user need not send the second): mtltest3d 28 ok, 0 WRONG, the scene 24.4 frames a second (23.9); Core Image's
  process ends with 1 ok (metal53: filters work), a Core Image kernel from an app's own source stays WRONG ("Cannot find a valid stitchable Metal function"): minor. Kernel 0227 is on in the log.
  **iOS 27's driver 25 of 26**: Depth16 and BGR10_XR right now; the 3D scene black, each frame's fragment job "exception 0x59, tile range fault".
- 25/12 11:15 (UTC+1): **why the scene was black on iOS 27's driver** (tools/ios27/metal/scion-v7.patch): scratch was sized by THREAD_MAX_THREADS (768 a core), the G52 lays it out by
  THREAD_TLS_ALLOC: **0x400 = 1024 a core on this phone** (malitest's own line, in 39 old fetches; SweetMali already answers it, Mesa's kmod asks it, mali-metal never did). A pass whose shaders
  spill then wrote its last quarter over what lies behind: here the pass's framebuffer descriptor. Seen in the hang report: the words behind the scratch read 1.0f 1.0f, which nobody packed.
  Corrected for passes and kernels, unknown = 1024; test: scratch by THREAD_TLS_ALLOC and no descriptor in it. The hang report read the render targets without the depth extension's 64 bytes:
  corrected. The made-up G52 (drm/) says 0x209 and 1024 now. Host: all checks passed (their number varies by a few between runs). The phone has to confirm it (iOS 27's first start has mmcheck too).
- 25/12 11:15 (UTC+1): **iOS 27's window server drew 64 bits a pixel** ('w40a', seen in QEMU's "SWEET FB: swap" lines; iOS 16: 'BGRA'): HasExtendedColorDisplay (MobileGestalt) sets the
  display's flag, IOMFBDisplay::framebuffer_pixel_format() then takes 'w40a'. Apple's switch: CAEnableDeepFramebuffer = false in the global domain (read by every program), now in tune.py.
  Twice the memory traffic of a frame saved, and the driver's pass into the panel's frames takes 32-bit surfaces only.
- 25/12 11:20 (UTC+1): **iOS 27's kernel gets `sweetprova=SECONDS`** (xnu27/README.md): a start on the phone without a system. The card is only read, keys, touch and GPU start as always, then the
  watchdog brings the phone back to Android, where the whole text is in /sys/fs/pstore/console-ramoops-0. For the new kernel's first time on this phone, before anyone downloads 10 GB for it.
  The payload for it has no "map" in /sweet-ufs. xnu27 run 51769045335. `iosfile put` writes Android's time into the boot-args (tried on a computer).
- 25/12 11:20 (UTC+1): iOS 27 drawn at **750x1670** (375 points, as the user chose on iOS 16; canvas in the device tree + sweetfb_w=750 sweetfb_h=1670 sweetfb_ppi=326): 18 % fewer pixels than
  828x1844. In QEMU backboardd's surfaces are 750x1670 'BGRA' 3072 bytes a row now (observed).
- 25/12 11:20 (UTC+1): tools/ios27/metal/install.sh: TEST=mmcheck runs the driver's 26 tests once on the phone, five minutes after the first start (/private/var/tmp/malitest-mm.log).
- 25/12 11:40 (UTC+1): **iOS 27 at 750x1670 seen in QEMU** (run L1, kernel of xnu27 run 51764806040, CPU drawing, first start of a cold volume): lock screen after 13 minutes, home, Settings and the
  whole keyboard laid out right. The first tap on a text field gave no keyboard for a minute (kbd waits for securityd, whose reads are held back behind the first start's work), the third one did.
  Seen missing at every width: the clock in the status bar, the icons' names; widgets and dock white. No "UIStatusBarVisualProviderClassName" needed.
- 25/12 11:40 (UTC+1): xnu27 run 51769929754 = the kernel with sweetprova (51769045335's artifact lay on a host this container may not reach). In QEMU: card read, "SWEET PROVA: 20 s ... the end". The
  payload for the phone (payload-ios27-prova2.bin, sha 41e08d10) handed over 11:37; its result is awaited.
- 25/12 11:55 (UTC+1): **Wi-Fi for iOS 27: a driver for this very chip exists** (github.com/oosexgang/xnu-kernel-mtk-helio, branch ios27, c408a46, MIT; MT6768 + MT6631; that repository is what the
  user's link of this morning is made from). Its CONNSYS, Wi-Fi and WPA2 files are in the fork now (xnu27/README.md), off by default, compiled only against iOS 16's headers so far. Needed from the phone:
  where Android sets the radio's memory aside, and the names of its firmware files. It also has battery (MT6358), Bluetooth, audio, camera: next to read.
- 25/12 12:20 (UTC+1): xnu27 run 51773556090 = the fork with the Wi-Fi's files compiles and links on the Mac (artifact on a refused host: run again with the MT6358's battery, `mtkbatt=1`, d17edae:
  51776336685, 51776597528). Neither has been on the phone.
- 25/12 12:20 (UTC+1): QEMU run W1 (the final driver, a made-up GPU): a cold volume's first start, then all 18 apps, Spotlight, Control Center, notifications, App Library, Today, edit mode, switcher:
  nothing refused by the driver, 491 shader files (1.4 MB) taken out of it for the phone's root. iconservicesagent stayed at 100 % of a core there and drew icons without end: a made-up GPU gives
  empty pictures, so this may be QEMU's alone; to be looked at on the phone.
- 25/12 12:20 (UTC+1): **the status bar without its time: found.** Not the GPU: SystemStatusUI has no layout for a notch at 750 pixels and falls back to a bar with a battery only (seven
  STUIStatusBarVisualProvider_Fallback in SpringBoard's memory, `tools/ios27/guestobj.py`). Two words of the shared cache (tools/ios27/cache-words-lamu.txt): the iPhone X's bar takes 750. In QEMU run L2
  now. The idea came from scion-kernel's PIXEL10.md, which had it at 1080 pixels.
- 25/12 12:20 (UTC+1): the icons' names and the wallpaper: at the end of W1 (20 minutes of home) the label views were there without pictures (PosterLegibilityKit's image views empty,
  MappedImageCache empty) and PosterBoard had made 273 files; scion-kernel's warm-root.sh waits for 1100 to 1400 and says the names come last, after 30 to 48 minutes. L2 runs long to see it.
- 25/12 12:25 (UTC+1): the radio's memory and firmware names were in lamu-info.tar.gz all along (Android's boot log of 19/11: consys 0xbf000000 + 4 MB, wifi 0xbe000000 + 4160 KB; firmware-list.txt: the
  very names the driver asks for). `iosfile pack` (new) makes a drop package on the phone, and `ios27.sh avvia` with a payload that has connsys_step= puts the firmware into iOS's volume, checks the
  addresses against /proc/iomem and turns Android's Wi-Fi and Bluetooth off before the jump. Tried on a computer with stand-ins.
  launchd starts com.apple.wifid only where the device tree has a "wlan" node (scion-kernel docs/ios27/WIFI.md; true of our root's job too): tools/ios27/phone.py puts it into a payload with
  connsys_step=, so one volume serves both starts. The imported driver's own switch "connsys_dma" (its DMA towards the radio's serial line) had the name of our memory argument: now connsys_btif_dma
  (in kernels before this commit the text of ours is read as "on", which is its default).
- 25/12 12:45 (UTC+1): Kernel run 51776336685 (d17edae: Wi-Fi + battery, both off) linked, taken. Never started on the phone.
  STATUS BAR: corrected (run L3, the CPU drawing, sweetfb_w=750): the time is there, at its place, 12:36. NOTE: runs W1 and L2 were made without sweetfb_w/h/ppi, so their panel was 828x1844 while the
  device tree said 750: always give the three (as the phone's payload does). L2 (828) had no time on the home screen even with the two words: they are for 750 only.
  LUCA (11:34 UTC): one thing at a time, each with its own test, as before. So: short start, then iOS 27 with neither battery nor Wi-Fi switched on, its GPU, then battery, Wi-Fi, audio one by one. The audio
  research is stopped (what was found is in the project's memory: two FS1815 amplifiers on I2S3).
- 25/12 13:15 (UTC+1): NAMES UNDER THE ICONS: nothing is broken: iOS draws them last. Run L3 (second start of a card, the CPU drawing): all icons after 5 minutes of home screen, the names between 11 and 15
  minutes (files in Caches/MappedImageCache/com.apple.springboard-*), 786 poster files. iconservicesagent's 100 % of a core is the first drawing of every icon in every look, each saved once
  (systemgroup.com.apple.lsd.iconscache, 134 files in 30 minutes and still going; about 10 s each by QEMU's CPU). Still black or white there: wallpaper, widgets, dock (materials: the GPU's work).
  THE PHONE'S VOLUME IS MADE: install.sh + tune.py CA_SOFTWARE=0 (MM_WATCHDOG_S=30), 491 compiled shaders in it, cold card, `fromapple make`: recipe 103 MB in 316 s; `fromapple follow` made the
  volume again from Apple's server, every sum right, 190 s. That very volume (not the card it came from) now starts in QEMU (run F1, made-up GPU). Payload: tools/ios27/phone.py with kernel 51769929754, the one
  of the short start, neither battery nor Wi-Fi. NOT handed over: Luca's prova.txt comes first.
  "Settings" instead of "Impostazioni" on the home screen: our own fault: stage.py threw away the languages with a device's name ("it~iphone") from 26 of 6958 .loctable files (Settings' and Phone's names,
  keyboard, mobile network). Corrected; the 26 files taken again from Apple's disk (fromapple's APFS reader). The recipe is made once more after that.
- 25/12 13:35 (UTC+1): Run F1: the volume that `follow` had made, from cold, with the made-up GPU: lock screen after 12 min 50 s, home; 5 shaders compiled beside the 491 it had; refused only what iOS asks for
  "if you have it already" (binary archives) and cameracaptured's renderRect ("the Bifrost compiler gave no code": to be looked at with the camera). The last recipe, with the 26 files: d372e1d0, made in
  202 s, followed in 82 s, every sum right. It waits on this computer for Luca's prova.txt, with payload-ios27.bin (0377527f).
- 25/12 21:45 (UTC+1): **THE SHORT START ON THE PHONE IS GOOD** (payload-ios27-prova2.bin, 21:34; prova.txt = console-ramoops-0, and three photos): iOS 27's kernel for the first time on the G05.
  8 of 8 CPUs, A75 at 1999 MHz; panel 720x1604 shown as 750x1670, a frame every 16,719 us; eMMC's DMA test OK (128 KiB in 601 us), "userdata" found at block 0x24f800, 204,476 MiB, opened read-only, nothing
  written; clock right; GPU_ID 0x74021000, 900 MHz, "came up to step 6 of 6", accelerator registered; 5 taps read right, longest gap 8 ms; volume up, down and power; 21 C; the text survived the reset, Android
  back by itself after ~90 s. Harmless: "Couldn't alloc class StarbiteAccelerator", one SPI transfer timeout.
  **iOS 27 HANDED OVER**: folder ios27 in Luca's Downloads: ios27.rec (d372e1d0), payload-ios27.bin (0377527f), fromapple (a51cecbd), iosfile with `pack` (a58a0965), ios27.sh; the sums checked on the PC. All
  but the recipe also in the project's files. Asked: scarica, stato, metti; Luca sends what `metti` says BEFORE `avvia` is given. Then the first real start, with neither battery nor Wi-Fi.
- 25/12 22:40 (UTC+1): **iOS 27 IS ON THE PHONE'S CARD**, in Android's userdata: `scarica` done in 2725 s ("done and checked: 15335 MiB"), `metti`: 24064 MiB made in 8 s, 178 runs, list ce18f07a, first block
  0x24f800, proven at 24 places, 15338 MiB written and read back in under 4 minutes, "the file is where it was filled". `avvia` given to Luca at 22:38; asked for photos, ios27-log.tar and console-ramoops-0.
- 25/12 22:45 (UTC+1): **iOS 27.0.1 RUNS ON THE MOTO G05** (photos): Apple's logo at 22:39, lock screen at 22:40 with wallpaper, date and glass clock drawn by the G52, home screen at 22:42: wallpaper, all icons,
  Italian names, the search button and the glass dock. Touch and keys: nothing at 22:41-22:43, then "lo fa lentamente" (22:44): they arrive, late. Both widgets (Meteo, Calendario) were white at 22:42 and drawn by 22:43
  (Luca). No time and no battery at the top of the home screen in the 22:42 photo (the lock screen has the battery). Logs awaited.
- 25/12 23:25 (UTC+1): **THE LOGS OF THE FIRST REAL START** (ios27-log.tar): the G52's driver is right on the real chip: mmcheck 26 of 26 (the 3D scene that was black under iOS 16: 72.1 fps), mtl27test PASS, 0 faults,
  0 resets, 900 MHz. backboardd and SpringBoard never ended. Ended by the 5 s below, most likely: the posters ("scene-create watchdog transgression"). Not looked into yet: WeatherPoster (an exception while it reads
  an XPC message), AegirPoster (an assertion), duetexpertd (a null read), chronod once at the start.
  **ONE IMAGE EVERY 5 SECONDS** (Luca; the log: 1-2 swaps in 10 s for 15 minutes, 13 ms of GPU each, the frames' first jobs 5.00-5.02 or 10.01 s apart): QuartzCore's CA::EDRClient::client() asks backboardd's own server
  com.apple.libEDR.Notification for a client; nobody answers. Read in the code: the answer's block takes the client's lock and calls reload_potential_headroom_locked under it, a request that waits 5000 ms; the
  render thread calls client() at every frame (IOMFBServer::set_edr_enabled) and waits for that lock; with no client the next frame asks again. Found first on the Galaxy S9 with the same 24A446 (scion-kernel,
  docs/ios27/GPU-PATH.md; userland/src/sbca.c makes it return 0). Every caller of ours takes a 0 (cbz). Two words: 0x184787f88 -> mov w0, #0; ret (tools/ios27/cache-words-lamu.txt).
  In QEMU (made-up GPU, k7, 750x1670): run G1 without them: libEDR's worker in every stack of backboardd taken (guestps.py), once inside reload_potential_headroom; runs F1 and W1 without them: under one swap in 2 s for
  98 % and 94 % of the time; run G2 with them: libEDR in none of the stacks, 195-212 swaps in every 10 s, minutes on end, backboardd and SpringBoard stay.
  INTO THE VOLUME THAT IS ON THE PHONE, without another 10 GB: new `iosfile poke FILE /IOS/PATH OFFSET OLD NEW...` (single words in a file's own blocks, only if all are the old ones; read back; tried on a small volume, over
  a hard link, and on QEMU's card with 1488 sectors in its journal), tools/ios27/correzioni.txt, put in by `ios27.sh avvia`; `ios27.sh correggi togli` takes them out. The cache's page hashes need nothing (75 % are
  wrong anyway since the rewrite, cs_enforcement_disable=1). HANDED OVER 23:24: iosfile f85518a9, ios27.sh 63d06647, correzioni.txt 67586a6a, in Downloads\ios27. Asked: how it moves, time and battery on the home
  screen (both there in QEMU's run L3), ios27-log.tar.
- 25/12 23:35 (UTC+1): **THE START THAT STANDS STILL: CAUSE FOUND** (two in a row, 23:25 and 23:28, `avvia` with the new correzioni.txt; the phone came back by itself, reboot reason hw_reboot; console-ramoops-0 of both). They
  stop at the same place, before anything of iOS runs: "SWEET BIGCLK: A75s at 849 MHz ..." said, then never "SWEET RTC", never "A75s now at 1999 MHz", none of their time-outs; the display and, 30 s later, the touch
  screen's thread still speak; 31 s after the mount the watchdog resets (0227, which did just what it was made for). rtc_set_calendar (0143) uses the PMIC wrapper's channel WACS2 without the lock of its other users (0195), and since
  0193 the A75s' voltage goes up over it in the same moment. In 80 kept logs the time came first 75 times and after the A75s' first line 5 times, all well; in these two they were at it together. Same place as the start of 25/12 09:50
  under iOS 16. Inference, not seen directly: the wrapper stops answering, and who reads it stands still. **0228**: the time read under the same lock (sweet_pmic_read). iOS 27: run 51857556484 (435304e). iOS 16, for the reserve:
  xnu/patches/0228, built here: payload-metal52-750sb.bin (e28e1a3b, = metal51 + 0228), /mnt/project-files/giro99, not handed over yet.
  iOS 27's kernel k9 = run 51857556484, linked in 4 minutes (217f4161; k8 + 0228, Wi-Fi and battery off as before); in QEMU it starts launchd, SpringBoard and backboardd (run G3; the time is not read there). HANDED OVER 23:36:
  payload-ios27-2.bin (82ffb1fe = payload-ios27.bin's tree and boot-args + k9), `ios27.sh avvia payload-ios27-2.bin`.
- 25/12 23:55 (UTC+1): **THE THIRD START IS GOOD** (23:36, payload-ios27-2.bin = 0228 + the two EDR words; ios27-log3.tar, photo of 23:38): it starts at once, apps open, time and battery with the bolt are at the top, Impostazioni
  drawn well. Both corrections are so confirmed on the phone (0228 by one start so far). Still wrong: "lagga un casino nelle animazioni, le salta completamente e passa alla schermata" (Luca); Wi-Fi's and Bluetooth's icons in
  Impostazioni are blue squares without a symbol (minor); callservicesd, chronod, contextstored ended once (not looked into).
  **THE LAG, WHAT THE LOG SAYS**: not the GPU: 100-400 ms of work a second at most, 0 faults, 900 MHz. Once an animation runs it runs at 60 (94 of 138 pictures one refresh after the last), but the first picture comes 171-627 ms after
  the finger. The 10 pictures a second at rest are the second hand of the Clock's icon, not a fault. Not the kernel's stand-ins for arm64e's instructions either (tools: counters in the guest's memory, all 0). In the stackshots that iOS
  itself keeps in its crash reports (first start): ~1700 threads in 443 programs, the default ones (priority 31) beside the interface; of the idle time CPUs 6 and 7 have half as much as the others.
  CAUSE, READ IN THE CODE, NOT PROVEN YET: this tree sends every thread of priority 31 and more to the two A75s (the Galaxy S9's rule: four fast cores there) and never makes room for the interface: 0215 and 0216, which made iOS 16
  "piu fluido", were never brought over. Now they are, with 0194 (how long the display's thread waits) and 0224 (whom a late picture waited for, up to 700 ms back) and a list of who uses the processors: commit after 9661995, run 51859972889.
- 26/12 00:45 (UTC+1): **THE LAG'S REAL CAUSE, SEEN** (Luca sent the Metal driver's own text, mtl2.log, at 23:59): the window server's thread stands still while mali-metal compiles a shader that is asked for the first time, 2 to 7 s
  each, ~90 s in two starts ("new to commit 7733.9 (... compiles 6 in 7230.9)"); a picture without a compile takes 1-15 ms on the processor. Almost all of it is one shader of QuartzCore's, `fixed_frag_lph_cph`, each time with another set
  of ~60 function constants. What the entry above gives as the cause (the scheduler) is a real difference to iOS 16, but not this. In that same entry's kernel 0215's hook sat in a function that this board never calls; moved (ed2d594).
  **Cured in three ways**, all in tools/ios27/metal:
  1. The translator (tools/mesa/air): the shader's constants go into one struct written by a static initializer, and the reads of it became known only after everything had been translated (79,000 instructions for nothing). Now what an
     initializer writes is followed while translating, so dead branches are never translated: 543 ms to 28 on a computer for one of them, and with parsed modules kept, 8. The 131 pipelines of a QEMU journal: 27.9 s to 0.6. Checked:
     of 113 binaries 104 are the same byte for byte, 9 differ in order only (read by eye); 94 of 94 of iconservicesagent's the same; `make test` 21319 checks. On the phone expect tens of ms in place of seconds.
  2. The ready-made cache, 491 files before: a run of all of iOS in QEMU (J1: 17 apps, Library, Today, Settings, keyboard, Spotlight, Control Centre, menus, edit mode, switcher, posters) with the journal on; every pipeline also in the other
     colour formats that iOS uses (journal-cross.py: RenderBox keeps the format in its first function constant); `cache.sh`: 2294 files. Found on the way: PencilKit has an `uber_fragment` too, and the tool took that one for
     RenderBox's: the first library that has the name AND the constants, now.
  3. Not switched on, for later: QuartzCore and RenderBox first ask for a general pipeline that can draw anything ("only if you have it": options 4), draw with it and compile the special one in the background (read in
     `CA::OGL::MetalContext::draw`, 0x18448d880-0x18448dab0). They get a no, so they wait. It can be made (28,096 instructions, 356 KB, about 990 cycles a pixel at worst), but nobody has seen it drawn on this GPU.
- 26/12 00:45 (UTC+1): **WHAT LUCA ASKED FOR TONIGHT** (gone to bed 00:13): "a sto punto aggiungi wifi batteria" (so both now, not one at a time), "audio lascia stare per ora se è da scrivere", and other fixes found on the way are welcome. Audio stays frozen.
  - Kernel 0229: Android leaves the cores' bus (CCIPLL) at 855 MHz, MediaTek's table has 1187 beside A75s at 2 GHz; its two voltages first, then the hop (FHCTL channel 8). `sweetccimhz=1` only says. Run 51860764711 (3b6c140, 20 min). Not on the phone yet.
  - Wi-Fi, a fault found by reading before its first run: iOS's Wi-Fi program looks for `en0` once, as soon as it runs; the import made it 40 s later, with the radio. Now before the root (48dab9f, run 51865376920).
  - Battery (lamu_battery.c): read again whole; all its talk with the power chip is under 0228's lock. No fault found.
  - 8 processors in QEMU on a computer with 4: the run queue's lock is waited for by everybody (the same with the phone's kernel k9, seen by sampling: thread_quantum_expire, csw_check), so such a run is slow and says nothing of the phone.
  - `ios27.sh avvia` puts novita.pkg (new files) and, for a payload with Wi-Fi, the radio's firmware into the volume as one package (there is room for one); the same package has the same number, iOS takes it once.
    `ios27.sh log` brings mtl2.log and the journals too.
  - Programs that ended by themselves in the third start: chronod, callservicesd, contextstored stop in QuartzCore's `query_displays` because the window server did not answer (the same standstill); MercuryPosterExtension is ended by
    its watchdog in the same call; AegirPoster wants tile shaders (not there); WeatherPoster an exception, not read.
- 26/12 01:30 (UTC+1): **WHAT QEMU SAID IN THE NIGHT** (all made on a computer, nothing of it on the phone yet)
  - New driver + ready-made shaders, two whole runs (P3, P5: lock, home, Library, Today, Settings with its search field, Spotlight, Control Centre, Notifications, Safari, Calendar, Clock, Music): every place opens. The cache's list grew
    from 2294 to 5267 files: each pipeline of Core Animation's also with every way of using its image that a journal shows, Settings opened for real (its icon is at 108,1136: the runs before had missed it), and pipelines of
    2 samples made with 4 as the phone does (SampleCountTwo.h).
  - The GPU is not what is short: the phone's own kernel log has it busy 42-50 % at 45-54 pictures a second; 750 to 720 costs 1.15 ms a picture; the longest passes 17 ms, in one burst.
  - **Kernel 0215 + 0216 tried for the first time** (k12, 0aaa7d5, run 51866639091): they were fixed to CPUs 6 and 7, which a 4-CPU QEMU has not; now the first two of `sweetfast=` (`sweetfast=0xc` there). The display's thread waits
    0.2-0.5 ms on average behind a machine that is full (P5), before 6-10.
  - **The window server ended itself, "it returned 70" (P5 three times, J1 and P3 once): FOUND.** It is mali-metal's own watchdog (native-metal/src/queue/wait.c): the render thread waits for the queue's submit thread at every
    picture, and that thread had not run ONCE in 30 s. It was made by a plain pthread_create(): priority 31, below every thread of an app in front. The phone's log has no such stop (queued 0.1 ms at most, 8 processors), but it is the
    same inversion. Now both threads of a queue are user-interactive (scion-v7.patch, dfadee4; driver UUID 4C4C4443-5555-3144-A135-0C7199C0CD5A).
    Proven (P6, the same card, kernel and load): the first window server draws and stays; the first picture comes ~2 minutes after the start in place of ~5, two restarts later.
  - **iOS's half of the Wi-Fi: proven** (P4, the CPU drawing): en0 is there before the root; configd and wifid take it as Wi-Fi, IO80211 falls back to its ioctls, Settings > Wi-Fi opens, the switch is on, "Altre reti" searches.
    In QEMU the radio's memory has to be named elsewhere (connsys_emi=0xa0000000,0x400000 connsys_dma=0xa1000000,0x410000: 0xbf000000 is the kernel's own there, and it then starts nothing). The radio itself: only the phone.
  - The Wi-Fi and Bluetooth pictures without their sign in Settings: right when the CPU draws (P4). They are files that iconservicesagent made with the GPU and keeps (systemgroup.com.apple.lsd.iconscache, com.apple.IconsCache/*/UUID.isdata:
    48 bytes, then the pixels). The package deletes that cache once, so that the new driver draws them again; `ios27.sh log` brings it, to see what the phone's GPU makes.
  - `ios27.sh avvia` turns Android's Wi-Fi and Bluetooth off for the radio; `ios27.sh log` turns them on again if they were on (a8a3c76).
- 26/12 01:55 (UTC+1): **THE SCREEN GOES DARK, AND THE CPU WITH IT** (nothing of it on the phone yet)
  - P6 to its end: every place, Safari, Calendar, Clock, Music, one window server for the whole run; 42 pipelines made in it (57 with their journals' other forms were not in the list). They are in the cache now: 6090 files for QuartzCore's
    family, 2525 for RenderBox's (novita5).
  - **The panel's light** (9281bfa; run 51871300239 did not compile, `hz` needs sys/kernel.h; next one): Luca's "rimane acceso cosi" of 23/12. This phone's own modules are public (LineageOS/android_kernel_motorola_lamu-modules, lineage-23.2): the panel makes the light itself, DCS 0x51
    with 11 bits, sent in the front porch by the DSI's video-mode command registers (0x14014130, 0x14014134). bsd/dev/lamu_panel.c, `backlight=1`, xnu27/README.md. iOS 27 without AppleARMBacklight never says display off; with it (P7, kernel
    k12): CoreBrightness gives `brightness-nits` in small steps (486 to 265 nits in the first dim), and the Power key brings "display off" and "display on" every time. Read, not known: whether the panel takes the command from XNU.
  - **The A75s in the dark**: they stood at 2.0 GHz and 1.1 V day and night (0193). 20 s after the display is off they go to Android's own parking place, 849 MHz at 0.675 V; Power or a display on brings them back in ~5 ms. The steps proven with
    made-up registers (never too little voltage for the clock, VSRAM within 200 mV, a step that does not read back). `sweetdark=0` turns it off.
  - **Holes found by reading the phone's third log again**: (a) "tried to access a compressed file of unregistered type 16": the pictures iOS keeps of its apps (shown while an app opens and on the app switcher's cards); the kernel has
    the reader (Scion's decmpfs_lz4.c), nobody had turned it on for this board: `decmpfs_lz4=1`, built in now. (b) "hfs_clonefile: cluster_write failed - 34", 22 in one start: HFS+ defragments a file at its first open and with 4 KB blocks
    on 16 KB pages always fails at the end (ERANGE in hfs_vnop_blockmap: the last page goes past the file's last block): up to 20 MB read and written for nothing each time. Not done any more on this board.
  - Read and left: chronod, callservicesd and contextstored abort when the window server gives no displays for 5 s (`query_displays`, 0x1844ea824, _CASGetDisplays = 0xfb294002 or -308): a slow start of the window server, launchd starts them again.
- 26/12 04:20 (UTC+1): **THE SCREEN NEVER WENT OFF BY ITSELF: SPRINGBOARD ASKED FOR THE MODEM EVERY 2 SECONDS** (tools/ios27/telephony, 20d83ad; progs27 run 51888260260)
  - k16 = run 51880600133 (51879920912's artifact is on a storage host this environment may not reach), k17 = run 51882399350 (317dc81) = the kernel to hand over: 0230 + `sweetturns=2` as a choice, the panel's command without a busy wait.
  - 0230 compared in QEMU, same card, second starts, the same old touches in each (285 touches and 30 key presses of earlier runs came again: `finger.py CARD new` was not run before the start; five quick presses are also Emergency SOS, whose
    screen then draws without end): `sweetturns=0`: lock screen at ~225 s, 380-450 threads waiting at 250-330 s, group "system" starved for 303 s; 1: ~233 s, 220-280 waiting; 2: ~240 s, 220-309. Default 1.
    On the phone the crowd is short: launchd's log of the third start: 323 programs, 0.1 s each in the middle, at most 7.3 s, all in the first seconds. So the gain there is seconds at the start, not a cure of the lag.
  - The idle timer, followed with QEMU's gdb stub on a running guest: `-[SBTelephonyManager _serverConnectionDidError:]` -> 2 s later `_handleTelephonyDaemonRestart` -> `handleCallControlFailure:` -> `updateSpringBoard` ->
    `resetIdleTimerForReason:`, for ever, because CommCenter is not started (no "baseband" in the device tree... and it could not run). The phone's own log (third start): 93 failed look-ups of com.apple.commcenter.xpc by SpringBoard alone in 150 s.
    With that one call taken out of the guest's memory the timer (6 s on the lock screen) ran out and the display went off by itself: "backlight 7 of 2047", "display off".
  - Cure: telephonyd of Scion-Project/scion-kernel (MIT; docs/telephonyd.md there describes this very fault): answers CommCenter's two services with "no SIM". In QEMU: started on demand in the same boot that brought it (launchd reads its list
    after sweet-drop), 307 methods, every client answered, SpringBoard's loop gone. install.py puts the job into launchd.plist; the package takes the two test jobs (mtl27test, 60 s after each start, and mmcheck) out of it: both were right on the phone.
  - `disable-attention-checks=1` (Apple's) stays in the payload: without it AttentionAwareness wants the Face ID camera.
  - Seen to the end with telephonyd in, no old touches (S4, `sweetmali=4`, 03:40-03:51 UTC): lock screen, Power off and on, then the 6 s timer ran out and "display off", "backlight 0" came by itself; Power brought the light back to 542. The computer
    is overloaded (about 680 threads waiting for 4 processors), so the notice took about 90 s to reach SpringBoard there. InCallService was not started: in S1-S3 it was the Emergency SOS screen, from my own replayed key presses, not from telephonyd.
  - SAFARI WITH A REAL PAGE (S6-S8, tools/ios27/webt: a server inside iOS and a job of the user "mobile" that opens its page; FrontBoard refuses the same from the package's own `--run`): "page loaded, 375x645 dpr 2 cores 4", fib(27) 366 ms, a loop of
    20 million 324 ms, regular expressions, WebAssembly (42), a worker (42), canvas and WebGL ("WebKit WebGL"; their pixels read 0 because `sweetmali=4` draws nothing). WebKit's GPU process works with our driver.
    In QEMU only with one word changed in the guest: Safari ends its GPU process when it does not answer for 3 s (`GPUProcessProxy::didBecomeUnresponsive`), and with 700 threads waiting for 4 emulated processors it never does. Not expected on the phone (no such crowd after the first
    7 s), but if a page there stays white, look for "SWEET END: com.apple.WebKit.GPU ... Terminate process" first.
  - `iosfile pack` of the package with other files (what `ios27.sh avvia` does for the radio's firmware) tried with the real one under qemu-aarch64: the same 8626 entries and the new one.
  - The package to hand over, novita.pkg (package 1798254594, 8626 files, sha256 c7d23a5a...; private, it holds shaders made from Apple's): driver 4C4C4443-..., 8615 ready-made shaders, telephonyd, launchd.plist; empties iOS's icon cache once.
    Put into the card as a whole (S5): "8626 files, 0 problems". Payloads with k17: payload-ios27-3 (03e41c23..., battery + Wi-Fi + light), -3b (5e7dc63c..., without them), -3c (4aba0b2b..., also the fork's own scheduler and memory clock).
- 02/01 14:30 (UTC+1): **THE NINETEENTH ON THE PHONE (ios27-log 16.tar and a video) AND THE TWENTIETH: GRADIENTS CONVERTED ONCE, NOT AT EACH PIXEL**
  - Luca: Weather opens with its data in ~2 s, squares gone, rain drawn; "Parzialmente nuvoloso" shows the empty blue gradient (NO CLOUDS); "ci mette un po' a cambiare sezione, poi esci dall'app e torna semi fluido". Measured: no crash, no panic; 55.6 % of the pictures late, nearly all in Weather, whose sky runs at 30 a second by its own design; 5-10 % outside.
  - **THE SLOW CHANGE OF SECTION**: 2-4 full-screen CAGradientLayers in each picture, every pixel converted Display P3 -> sRGB (six powers) in fixed_frag_lph_cph, 4-4.9 cycles a pixel: 10-12 ms of backboardd's 16 ms pass, plus 4.4 ms of Weather's own. Outside the app the gradients are gone.
  - **MM_RAMP** (mali-metal/src/ramp.c, on; 0 off, 2 also compiles the short function): from QuartzCore's own AIR, the colour steps (fc_color_opcodes0, numbers in buffer 4) come right after the sample and before the vertex colour. So the 256x1 RGBA16F ramp is converted once on the CPU (kept in 32 places by its bytes and numbers) and drawn with the same function without its steps (out of the shader cache). 3.67 -> 0.50 cycles, 4.25 -> 1.04, 5.17 -> 1.88. Checked against the real shader with the NIR evaluator (MM_PIPELINES_RAMP_CHECK, 1600 pixels a function): none differs for the usual ones, worst 0.0016; tests/test_ramp.c for the picture's own descriptors.
  - The first version never fired, seen in QEMU only (x37: "its pixels are not the processor's"): CoreAnimation's ramp is a texture over a buffer's row. Corrected (surface.c; a blit into that buffer ends it); x38: "ramps (per frame): 1.88 gradients of converted colours, 0.438 conversions; 0.00 converted at each pixel".
  - To read on the phone: "ramps (per frame)", and "ramp: ... converted at each pixel: REASON" (none wanted).
  - **THE CLOUDS: CAUSE NOT FOUND YET.** Their KTX pictures are whole and uploaded (ASTC 6x6 and 4x4, by CPU blits); particle_quad_frag gives the picture's alpha times the particle's, so one of the two is 0, or the quad is somewhere else. Rain goes the same way and is drawn. In QEMU WeatherPoster loads the clouds' pictures (1560x696) but never makes their pipelines (x37-x39; no weather data; the gallery's 20 s and FrontBoard's limits taken away with a library of QEMU's only). So the twentieth writes what is needed to draw them again on a computer:
    - MM_TELL (mali-metal/src/told.c, on): the 1st and the 300th draw of each kind of particles, twelve kinds at most: state, pictures, samplers, every buffer's bytes and the particles' numbers ("mali-metal: told: ...", ~8 KB a draw). To be run through tests/nir_eval.c with particle_quad_vert/frag.
    - "the fragment function's argument buffer [[buffer(2)]] names at byte 152: format ..., N of M words looked at are not 0", or "nothing (0)".
  - Cache: 46 short functions of the gradients and 33 new ones of the journal (u501: 3196 in the package). Driver out47, recall stamp 0x3a2ceee7, UUID kept, front end unchanged (fe19). Host suite: all 106885 checks passed. Package 1798897174 = novita-20.pkg (ffa71b01...), consegna24 (encrypted). Way back: indietro-16.pkg.
  - OPEN: Weather's own post_process (3.4 ms) and the cards' backdrops; the curtain's pass.
- 02/01 13:10 (UTC+1): **THE EIGHTEENTH ON THE PHONE (ios27-log.tar of 11:21 UTC; no words from Luca yet) AND THE NINETEENTH: THE CLOUDS' PICTURE, GLASS'S EDGE LIGHTS, 42 s OF SHADERS MADE WHILE WEATHER WAS IN USE**
  - Measured: Weather opened several times, no crash, no panic. 24.6 % of the pictures late [3096, 942, 41, 28; by the swap 178, by the GPU 783, other 163], almost all in Weather's windows.
  - **THE CLOUDS AS SQUARES, PROVEN** (VFX's own code, 0x1b2562980 and 0x1b2632d3c): for a particle's material VFX asks the binding's `bufferPointerType.elementIsArgumentBuffer`. Our front end's pointer type said NO, so VFX made no argument encoder and copied only the first 144 of the 176 bytes: no texture, no sampler, and what was left there of an old vertex description (the log's "names a texture at
    byte 152 with 0x10000600000410, which is none that is alive"). Cure in the front end (metal2/AirReflect.h, AirStages.h, KernelLibraries.h, ArgumentWords.h; scion-front.patch): argument buffers say what they are, members keep the number AIR gives them (also inside structures of resources, and number 0 when it is said). Tried over VFX's 651 functions under sanitizers. CI run 53291091386. Tried in iOS in QEMU too (tools/ios27/metal/argument-check.c in SpringBoard, x34 and x35): the clouds'
    pipeline made, its `material` an argument buffer of 176 bytes, VFX's own numbers 200 and 201 written at 144 and 152. To read on
    the phone: "native-metal: an argument encoder for material", and no more "none that is alive".
  - **STUTTER WITH WEATHER OPEN, 1: glass's edge lights.** backboardd's first pass cost 11.6-20 ms in every picture: 2-4 full-screen draws of fixed_frag_lph_cph with TdkfBvcm (key and fill light along a shape's edge, out of its distance field): 4.1-6.7 cycles for every pixel of the screen, to throw almost all of them away. New pass in air.c (mm_leave_early, MM_LEAVE=0 off): the distance and each light's depth
    come first, and where all are exactly 0 the pixel leaves: 26 instruction words instead of ~95. Checked with the NIR evaluator (MM_PIPELINES_LEAVE_CHECK=N of mm-pipelines): every pixel the same to the bit, thrown away or coloured, in all its variants. Of 1056 functions of the phone's journals only the 10 meant change. Log: "known constants (per frame): ...; N leave early".
  - **STUTTER, 2: fixed_frag_lph_cpf made on the phone.** Seven new kinds of its constants, 4.4-6.9 s each, 42 s of a core between the first use of Weather and the end (SWEET PROF: 11000 of the interface's samples in the compiler), and the 350-cycle general one drawn meanwhile. The seven and the 44 others of that log are in the cache; the general ones made again out of all 20 kinds known (11 lines, 182-362 cycles; the draw
    now takes the closest one even when a looser one is already there); and the function's translation, half of the work, is kept for its next kind ("its translation is kept"), same binaries.
  - **Weather's seconds**: opened ~50 s after the start, with 320-360 programs on all eight cores (777-799 %) and 24-29 MB free. Weather runs 138-190 % and waits for a core as long as it runs. Its shaders are no longer the matter (0.2 s). Compare with an opening 2-3 minutes after the start.
  - Recall stamp 0x3a2ceee7 (the phone's again-* files hold the old binaries, so the package brings them made again: /tmp/f27p/conv.py), UUID kept. Host suite: all 106853 checks. The way back stays indietro-16.pkg (front end and driver).
- 02/01 12:15 (UTC+1): **THE SEVENTEENTH ON THE PHONE (ios27-log 15.tar) AND THE EIGHTEENTH: WEATHER CRASHED IN OUR FRONT END**
  - Luca: widgets in place; Weather ~10 s, "ancora i quadrati", and it crashes at the second and third opening; Safari 1 s, Maps 3 s, Notes 2 s. Measured: 12.2 % of the pictures late (1621, 152, 38, 36; by the swap 180, by the GPU 142, other 35), 26.8 % before; no variant compiled during an animation; no panic.
  - **THE CRASH** (three reports, the same stack: _mmd_render_pipeline_new, bifrost_postprocess_nir, nir_opt_sink, nir_dominance_lca, range_minimum_query, address 0): particle_quad_frag with has_pbr_lighting (610) hands `constant` tables it read out of its argument buffer to its own lighting functions. air_to_nir.c binds a pointer argument into the callee and passed only its run-time offset as a parameter; the ADDRESS
    (air_ptr.base) stayed a def of the caller, a cross-function use: an assert in nir_repair_ssa with a debug Mesa, a null table in the release one. Never met before because the clouds were always asked for without constants (fixed in the seventeenth). Cure: bound_leaves / rebind_bound (and the slots' pair) pass base, offset and any number beside a pointer in a struct; constants are made again
    in the callee. Reproduced on Linux with the journal's S lines put into old R lines; then all 21 of Weather's pipelines built, and 1195 made-up combinations of its constants without a crash (197 refused only because the tool gives no linked functions). 1607 binaries of the phone's own journals are byte-identical to the old driver's, so the UUID is kept. Host suite: rc 0.
  - The squares of that run: see the entry above (the front end said that the particles' material is no argument buffer).
  - Weather's ten seconds: ~4 s go by between the start of the process and its first use of the GPU, pages read and decompressed (27-31 MB free, 87-550 MB compressed); then its shaders, now in the cache (23 files); then the network. To be measured again without the crash.
  - The heavy full-screen passes ("slow pass 10.9 ms: 74 draws") are their arithmetic: 3.74 screens x 2.9 cycles + 0.68 x 7.3 + 1.01 x 4.8. Only fewer pixels or fewer layers help. The log now says the two LARGEST textures of a draw (it said QuartzCore's 1x1 fillers).
- 02/01 11:30 (UTC+1): **THE SIXTEENTH ON THE PHONE (ios27-log 14.tar; Luca: "sembra leggermente andare meglio", still lag when the curtain comes down) AND THE SEVENTEENTH: WEATHER'S CLOUDS WITHOUT THEIR PICTURES, THE WIDGETS IN THE CORNER**
  - **Measured**, in a session of ~110 s with Weather opened 75 s after iOS's first picture: 26.8 % of the pictures late (1883, 594, 56, 40; by the swap 195, by the GPU 583, other 77). No panic, no crash of backboardd or SpringBoard. The sixteenth's cuts are proven by their counters ("groups (per frame)"). Not comparable with the earlier runs (short, other gestures).
  - **WEATHER'S CLOUDS AS PLAIN SQUARES**: VFX (Apple's particle engine) asks `-[MTLFunction functionConstantsDictionary]` which constants a function has, and with an empty answer sets none: our front end always answered `@{}`, so enable_texture_2d, blending_mode, animation_mode and 26 more of particle_quad_frag were 0. Now the driver says them (nmb_function_constant in
    native-metal, out of the AIR's function_constant records: name, number, type, required) and the front end makes real MTLFunctionConstant objects. The front end is new with it (metal27 on macos-26-intel, run 53279669062): **the front end and the driver go together both ways**; an old driver under the new front end lacks a call and is not used at all, so the way back holds both.
    Also four refusals of 1D views of one slice of a 1D array (VFX's ramps): made now.
  - **THE WIDGETS IN THE CORNER** (Luca's photo: Screen Time alone, large, over the status bar on the widget page of the lock screen): OUR OWN WORDS of 31/12 (1c53e50e4, 1c53d3444: icons and widgets stay up out of sight). Seen the same in QEMU with the processor drawing (x23: curtain down, then the widget page), so not the GPU. Read in SpringBoard's memory
    (layers and views, CA::Layer: superlayer +8, CALayer +16, sublayers +24, position +88, bounds +104, delegate +136): the eight places are right and empty, the eight widgets' views are children of the page's own view at 0,0, one over the other. With every widget made at once they are there before the list is in the page, and `-[SBHTodayViewController iconListView:didAddIconView:]`
    adopts each with bs_addChildViewController:, which hangs on the page what is not inside it yet. Cure: seven words, withSuperview: the icon view (cache-words-lamu.txt, correzioni.txt, 0x1c543334c).
  - **STUTTER**: 17 variant codes had to be made on the phone (fixed_frag_lph_cpf 5-9 s each, the 841-cycle whole function drawing meanwhile, passes of 17-141 ms): in the cache now. New: "general" variants (src/known_general.inc, 39): for the heaviest functions a few kinds that serve many draws (223-377 cycles instead of 841-877), only out of the cache, drawn while the
    draw's own is compiled ("by a function for more kinds"). Left: with the curtain or the lock screen one 750x1670 pass of 4-5 full-screen layers takes 12-13 ms where its arithmetic says ~4.6: the log says now what the large draws read ("<WxH format packed"), 40 passes and 120 frames.
  - **Weather slow to fill**: opened while 389 programs start (5-7 of 8 cores busy, 28 MB free, 522 MB compressed), plus ~1.5 s of its shaders made live (kept afterwards), ~2 MB of network. To be compared with an opening 2-3 minutes after the start.
  - Host: whole suite 106860 checks, exit 0. Cache c5: 33392 files.
  - QEMU (made-up GPU, this package): x25: no panic, backboardd and SpringBoard alive, "138 of 140 calls implemented" in every program, home, curtain, Weather opened (without data it draws no clouds). x28, with the seven words from the start: the same gestures as x23, and all eight widgets of the second page are in their icon views (SpringBoard's memory); x25, without them, had them in the page's view.
  - Proven in iOS itself (x30, a check library in SpringBoard, VFX's own default.metallib of 651 functions): particle_quad_frag says its 28 constants (enable_texture_2d 601, blending_mode 600, ...), particle_quad_vert 23, and both are made with them set, no error. Not seen: the clouds drawn (no weather data in QEMU), so only the phone says it. The first try (x29) looked hung in the copy of that library: only a low-priority thread starved by the start's programs; at user-interactive it takes seconds. The same start hits Weather's own opening.
  - **HAND-OVER**: /mnt/project-files/ios27/consegna21 (ios27-diciassettesimo.bin, encrypted = novita-17.pkg; correzioni-17.txt: two files this time; payload-ios27-12.bin unchanged). Way back: indietro-16.pkg (front end and driver of the sixteenth), never the sixteenth's own package alone. To read: "heavy pass" with what the large draws read, "by a function for more kinds", the codes of Weather's functions with constants ("known: ... compiled in"), and ask Luca: clouds, widgets, curtain, Weather at once and after 2-3 minutes, colours.
- 01/01 23:00 (UTC+1): **THE FIFTEENTH ON THE PHONE (ios27-log 13.tar) AND THE SIXTEENTH: THE BRAKE WORKS, THE GROUP CLEAR NEVER RAN, AND BLENDING INTO 16-BIT FLOATS COSTS FOUR TIMES**
  - **Measured**, in a short run (43 touches, ~20-30 s of use, so not like for like): late pictures 18.5 %. No panic, backboardd and SpringBoard alive. The brake (mo_panel_wait): waited 128 times, 13.2 ms on average, 34.4 at most, never in vain; 417 of 417 pictures in the panel's own frames (one in five copied by the processor before);
    scheduled to done p95 63.5 ms, 146 at most (130-161 and 322 before). In the worst second the GPU is busy 992 ms of 1000 at 900 MHz and gives 36 pictures: what is left is the GPU's work. 13.5 ms a picture on average. No function had to be compiled while in use (no "compiled in" line in this boot).
  - **MY MISTAKE**: group_clear of the fifteenth was worked out in mm_pipeline_new before rt_count and the blend states were set, so it was false for every pipeline: the group clear never ran on the phone. The host test set the flag by hand and did not see it. Now mm_group_functions, at the end of mm_pipeline_new; the test goes through it.
  - **THE CAUSE OF THE 6-11 ms PASSES** behind menus, folders and the app switcher: CoreAnimation's second target is RGBA16Float, which the G52's blend unit does not know: each blended layer runs a blend function (1.23-1.26 ms for a full-screen layer, ~0.3 if only written). Four cures in src/encoder.c, driver out41:
    (1) the zeros of a group are its tiles' beginning (the fifteenth's, now really); (2) CoreAnimation's one colour over the whole of them (the dimming) becomes the tiles' beginning too, when it covers the whole target: known by the hash of its two functions' code (mm_solid_code; MM_CODE_HASHES=1 writes the hashes, a compiler change needs new ones, otherwise it is just drawn);
    (3) where the target still holds zeros, a single rectangle is written instead of blended (fs_rsd_zero; a list of 12 boxes of what is no longer zero, struct mm_group). Off with MM_HIDDEN=0. To read: "groups (per frame)": what became of each such draw; "groups: one colour drawn:" why the first twelve were not spared.
    (4) a second target whose contents are nobody's, and which the first draw does not clear, begins with zeros too. In QEMU (x20-x22) the counters say so with CoreAnimation's own commands: the zeros a pass begins a group with are always spared (1.46 a picture in an animation), a colour when it covers the target; the colours still
    drawn there are small rectangles (5,0-236,32 of 236x32, 544,562-672,847 of 750x1670). How much the phone gains is not known before its log.
  - Host: the whole suite exits 0; new: 8000 random passes of zeros, blends, colours and readers against a model pixel by pixel (the same pictures; with the overlap test broken on purpose 575 differ).
  - Cache: nothing new needed. Compiler unchanged: same UUID and recall stamp 0xf659d974.
  - QEMU x22 (made-up GPU, this package): lock screen, home, Safari, Control Centre; no panic, backboardd and SpringBoard alive. Pictures themselves are proven by the host's model, not seen on a screen (that GPU draws nothing).
  - Handed over 23:20 (consegna20/ios27-sedicesimo.bin, encrypted; novita.pkg of 1473 files, package 1798840973), correzioni.txt as the fourteenth's (already on the phone), same payload-ios27-12.bin. NOT tried on the phone when written. To read: "groups (per frame)", "cadence (0208)", "display: waited". Way back: novita-15.pkg as novita.pkg.
  - Next levers: glass (dialogs' glass 11 ms a picture), CoreAnimation at 720 pixels itself (-15-18 % of the GPU, some hairlines may vanish), SwapWait answered in the kernel. Free A/B for Luca: Accessibility > Reduce Transparency and Reduce Motion.
- 01/01 21:50 (UTC+1): **THE FOURTEENTH ON THE PHONE (ios27-log 12.tar) AND THE FIFTEENTH: NOBODY HELD iOS BACK, SO 100-300 ms OF PICTURES QUEUED BEHIND THE GPU**
  - **Measured**: conversions 0.0 in every program, no panic, 42 C at most, the wallpaper at half scale 4.6 ms a picture. Late pictures 28 % in all, but more than half of the run was Maps with its location question (40-65 passes, 26-61 ms a frame); without Maps about 15 % (16 before). 38 variants of functions compiled while in use.
  - **THE CAUSE**: CA::WindowServer::IOMFBDisplay::can_update_ (QuartzCore 0x184435358) asks IOMobileFramebuffer's selector 6 (SwapWait) before each picture whether it may go on; ours answers yes at once since 0190 (kSweetFBSwapWait, SweetFramebufferLamu.h), 1085 times in ten seconds. So with the GPU behind CoreAnimation
    makes picture after picture: backboardd's command buffers took 130-161 ms (p95, 322 at most) from scheduled to done, 71 of 360 pictures found none of the panel's three frames free and were copied by the processor (5.7 ms each), 135 of 337 were shown with a later one already drawn.
  - **The cure, in the driver** (native-metal/src/queue/display.c, mo_panel_wait): all frames taken, the window server's commit waits for the next refresh to free one, 40 ms at most (MM_PANEL_WAIT, 0: as before); what the picture already is goes to the GPU first (mo_ahead_all). After a wait in vain no other until a frame is had at once. To read: "display: waited N times".
    The cleaner place is the kernel's answer to SwapWait itself: not done, it needs a new kernel and payload.
  - **Group clears** (src/encoder.c, group_clear): CoreAnimation begins a group by drawing zeros (attachment_clear_frag_lph) over the box in the second target, RGBA16Float: in most full-screen passes a whole layer, ~0.5 ms. When nothing of the pass was there yet and the target's contents are nobody's, the tiles begin with the zeros and the
    draw is left out (also kept by a pass that goes on with the next encoder). Off with MM_HIDDEN=0.
  - Cache: c5 32147 -> 33058 (+911, from log 12's codes and journals), c2 none. Driver out37, compiler unchanged: same UUID and recall stamp 0xf659d974. Host: the whole suite exits 0 (new: a wait in vain once, a frame that comes free during the wait, five group clears).
  - Also learnt: glass is ~39 % of the GPU's time; one blended full-screen layer costs 0.53 ms; 8 colours into RGBA16Float 2.4 times BGRA8; the programs are busy 94 % of the time and not bound by memory. RSZ0 takes 736 pixels at most, so the 750 -> 720 pass cannot be given to it.
  - QEMU x18 (made-up GPU, k38): lock screen, home, Safari, Control Centre; no panic, backboardd alive, conversions 0.0. There the kernel hands out no frames of the panel: the driver waited once in vain (41 ms) and never again, so **the brake itself is proven by the host tests only**. The kernel's count "none free" now counts the driver's questions (one each
    0.5 ms of a wait), not pictures: read "display: waited" instead.
  - Handed over 21:55 (consegna19/ios27-quindicesimo.bin, encrypted; novita.pkg of 1473 files, package 1798836025, sha256 979d2eba...), correzioni.txt as the fourteenth's (already on the phone), same payload-ios27-12.bin. NOT tried on the phone when written. To read: "display: waited" (how long, in vain), "in the panel's own frames (N times none free)",
    "scheduled to done", "cadence (0208)". Way back: novita-14.pkg as novita.pkg.
- 01/01 20:50 (UTC+1): **THE THIRTEENTH ON THE PHONE (ios27-log 11.tar) AND THE FOURTEENTH: iOS DREW IN COLOURS THIS SCREEN DOES NOT HAVE, AND THE DRIVER TRANSLATED EACH PICTURE AT EACH PASS**
  - **Measured** (this time also Settings and Safari): late pictures 20.1 -> 16.0 %, ~12.6 % without the seconds in Safari, of which the worst ten have more than half late. Refreshes missed in 100 pictures: GPU 15.6, processor 7.1. No panic, 56 C at most. The live wallpaper's cap works: 137 of its commits two refreshes apart, 5 one.
  - **THE CAUSE OF SAFARI'S 32-37 ms, and of a part everywhere**: "conversions as GPU passes N in": up to 18.9 a frame in backboardd, 6 in + 6 out in WebKit's GPU process, 1.4-2.1 ms each for 750x1240 or 1024x1024. MobileGestalt says the screen is P3 (the device tree has no "artwork-display-gamut": P3 is what an iPhone 11
    answers), so WebKit, SwiftUI and CoreAnimation's own copies use BGRA10_XR, BGR10_XR and the two-plane RGB10A8_2P_XR10 (550-555), which the Mali cannot read: the driver holds them as half floats and converts the whole picture before each command buffer that shows it, changed or not. Known from iOS 16 (round ak above: "artwork-display-gamut" = sRGB).
  - **The cure, five words of the shared cache and no new kernel** (correzioni.txt): the gamut's function in libMobileGestalt answers nothing (0x1afe728ac), and its three questions in the table (gamut, HasExtendedColorDisplay, ArtworkTraits) are marked as not kept, so that no program reads the old answer out of com.apple.MobileGestalt.plist.
    The table: 64 bytes an entry, the key obfuscated (base64(md5("MGCopyAnswer" + name)), 22 letters), +8 the function, +58 the place in CacheData (-1: none), +60 the kind. Taking the plist away instead (x14) does not work: nobody writes it again.
  - **The widgets** asked for another one by themselves: RB::ColorMode::pixel_format gives the two-plane '_RB4' (542) to this family of GPUs, which is converted too, on the Home Screen: now BGRA8 (one word, 0x1b359e37c).
  - **backboardd fell in x14** (exit 70, our own watchdog: a new queue's first command buffer "not scheduled" in 30 s): the queue's threads in the window server were born with the ordinary priority and raised themselves when they first ran, and with the processors full they never did. Now they are born with 54 (pthread attributes,
    explicit). Driver out36, compiler unchanged: same UUID and recall stamp 0xf659d974; MM_GROUP8 is off in the driver itself too. Host: both suites exit 0.
  - The live wallpaper at 50 % of the side (375x835) instead of 60.
  - Cache: the 277 pipelines the phone had asked for with the formats above, made again for BGRA8 (c0 550/552/554/542 -> 80, 551/553/555/543 -> 81): + 259 files (u501).
  - QEMU: x15 (made-up GPU, plist in place): MobileGestalt's words alone. x16 (the CPU draws; this package): a program in its sandbox gets HasExtendedColorDisplay = false and an ArtworkTraits without the gamut (posterscale.dylib says so once, lines "POSTERSCALE: HasExtended..."); Safari's tiles are BGRA (1024x1024; 550 on the
    phone before). White widgets and blank icons in that mode are from before (no Metal there, x5 the same). x17 (made-up GPU, this package, driver out36): 23 widget surfaces, all BGRA ('_RB4' before), "conversions as GPU passes" 0.0 in all its lines (0.3-1.3 before), lock screen, home, Safari, Control Centre; no panic, backboardd alive.
  - Handed over 20:50 (consegna18/ios27-quattordicesimo.bin, encrypted; novita.pkg of 562 files, package 1798831619, sha256 4d01860a...; AND correzioni.txt, to be pushed too), same payload-ios27-12.bin. NOT tried on the phone when written. To read: "conversions as GPU passes", "cadence (0208)", "POSTERSCALE", new 542/55x formats in mtl2.log;
    to ask: icons, widgets and photos, their colours. Way back: the last lines of correzioni.txt taken away after `ios27.sh correggi togli`.
- 01/01 19:30 (UTC+1): **THE TWELFTH ON THE PHONE (ios27-log 10.tar) AND THE THIRTEENTH: THE WALLPAPER STILL DREW 60, AND NEW GLASS BEGAN WITH THE WHOLE FUNCTION**
  - **Measured: worse than the eleventh, with other gestures** (the whole run was 390 s, most of it the start's minutes; at the end a question for the position, with a map, and Wallet): late pictures 10.5 -> 20.1 %; refreshes missed in 100 pictures: GPU 9.2 -> 23.3 (103 of its 170 in the last ten seconds),
    processor 6.4 -> 13.8. Not a like-for-like comparison, and not a better phone either. No panic. **The glitch: Luca did not see it any more** ("Non li ho visti") with MM_GROUP8 off: it stays off (one run: not a proof, but it was the suspect).
  - What worked: the still picture's conversion P3 -> sRGB is not made any more at the lock screen (that pipeline at 382 s, for the map, instead of at 15-20 s as in every boot before): its pictures 14-17 ms instead of 15-19.
  - **The live wallpaper still drew up to 50 pictures a second, 5.8 ms each** ("commits apart": 69 of 104 one refresh, 29 two; up to 396 ms of one second). The display link's 30 is obeyed, but each change of what the wallpaper follows (the finger that unlocks, the light) calls -setNeedsDisplay on its layer
    (nine places in the program), and that draws too. Now posterscale also refuses a drawable asked for less than 25 ms after the layer's last one (the program takes nil as "no picture this time") and asks the layer again when the time has come, so the last state is always drawn.
  - **Two frames of 34 and 30 ms, and those after them**: the panes of glass of the question (glass_background_sdf_all_lph, 60 cycles a pixel, three times the whole screen) drawn with the whole function though their variants were in the cache: a draw only asked the thread for them and went on. 78 of the 329 ms of the
    heavy passes of that window were whole functions. Now the draw itself reads what the cache has, 1-3 ms each, for functions of 12 cycles or more (src/known.c, mm_known_now); what is to be compiled goes to the threads as before. Driver out35, compiler unchanged: same UUID and, with RECALL_STAMP=, the same recall
    stamp 0xf659d974, so the phone keeps what it learned. Host: both suites exit 0.
  - What is left there is the glass itself: two panes of 21 cycles over 644x1320 that fade into each other, ~20 ms a picture however it is drawn.
  - Cache: 6 codes compiled on the phone (codes11) and its journals: + 161 files (u501), + 54 (u276).
  - QEMU x13 (made-up GPU, this driver and dylib): lock screen, unlocked ten times with slow drags, home, Settings: 300 wallpaper pictures, 7 put off, 1 of them one refresh after the last; the glass variants read by the draw (0-8 ms, once 55 with the disk busy); no panic.
  - Handed over 19:45 (consegna17/ios27-tredicesimo.bin, encrypted; novita.pkg of 303 files over the twelfth or the eleventh, package 1798828186, sha256 8a501feb...), same payload-ios27-12.bin. To read: "cadence (0208)", Mercury's "commits apart" and its line in "whose they were (0234)", "POSTERSCALE ... put off".
- 01/01 17:30 (UTC+1): **THE ELEVENTH ON THE PHONE ("ci sono glitch nelle animazioni e scatta ancora", "pezzi che glitchano") AND THE TWELFTH: THE LOCK SCREEN'S WALLPAPER, AND OUR OWN TESTS, TOOK THE GPU**
  - **Measured (ios27-log 9.tar; another run and other gestures than the tenth's)**: late pictures 19.8 % -> 10.5 %; refreshes missed in 100 pictures: GPU 16.4 -> 9.2, processor 12.5 -> 6.4; slowest pass 25.9 -> 11.3 ms. The same scene's passes only 7.6 -> 6.9 and 6.8 -> 6.1 ms: MM_GROUP8 is worth 0.27 ms a whole
    layer, not what was promised ("16 -> 8" was wrong). No panic, 55 C at most, Wi-Fi fine, 1 variant compiled live.
  - **The glitch**: cause NOT proven. Of the eleventh's four changes in the driver three do the same as before (read again); MM_GROUP8 is the suspect (the group's numbers cut to 0..1 and to 8 bits; what CoreAnimation keeps there above 1, below 0 or at a low alpha is lost). Luca got prova-glitch.pkg, which is
    the eleventh with MM_GROUP8=0; the twelfth has it off too (private/var/local/mtl2-env). To be taken out of the driver, or cured, when Luca has answered.
  - **The worst seconds are the lock screen's** ("whose they were (0234)"): MercuryPosterExtension 190-380 ms of the GPU a second, backboardd 540-750, its chains waiting 40-90 ms. Three things (no new kernel, no new driver):
    (1) 30 pictures a second instead of 60 (it asked for 30..120, 60 preferred; QEMU x7: 27 of its steps are two refreshes, 1 is one); `posterfps=60` the old way.
    (2) **the wallpaper's still picture** (ASTC 4x4, 750x1670, set by SpringBoard with -[CALayer setContents:]) calls itself Display P3, so the window server converted every pixel of it at every picture (fixed_frag_lph_cph TimgA3Xhf_IxrgN3Oc3mtc4nlnlnl: power, matrix, power, 3.9 cycles,
    ~2.7 ms of a lock screen's 15-19): tools/ios27/wallcolor gives the same picture the sRGB name (CGImageCreateCopyWithColorSpace; still ASTC). QEMU: that pipeline, made in each boot before, is not made in x10. A little less saturated; off with /private/var/sweet/wallcolor.off. First I thought of the
    live wallpaper's layer: it is sRGB already (x8, x10).
    (3) from before: 60 % of the live wallpaper's pixels (posterscale).
  - **Our own tests took the GPU while Luca was trying the phone**: sbfps.dylib started `mmtest tails` 60 s after each start and the bench 150 s after the first start of each driver: up to 338 ms of one second, and a core. Both have answered (tails: "kept": without the flush a pass is slower, 112 us against 84). Now only with
    /private/var/sweet/gputests.on.
  - **Handed over 17:30** (consegna16/ios27-dodicesimo.bin, encrypted): a small novita.pkg of 87 files over the eleventh (package 1798820454, sha256 00588f9f...), same payload-ios27-12.bin, driver out34. QEMU x12 with this very package, the CPU draws: lock screen, home, Settings as in x5, no panic.
  - Cache: + 83 files (the floats' variants of codes10; addall with MM_GROUP8=0 and 1).
  - Where a lock screen picture of 15-19 ms goes ("heavy frame"): the base 4.6-6.7 ms (2.7 of them the conversion), the blur's two halvings 2.0, the three passes after it on the whole screen 1.4-2.4 + 3.3 + 2.0, the scaling 750 -> 720 1.2-1.5.
  - Next: that last scaling; a full-screen layer with a colour matrix (2.3 cycles); cameracaptured's 5223 pipelines at each start (~50 functions, each made dozens of times; the 3.4 s of the first ones are waiting, not compiling: 3 compile in 0.1 s here).
- 01/01 15:00 (UTC+1): **THE TENTH ON THE PHONE ("Uguale, laggava comunque nelle animazioni, a volte vedevo fluido") AND THE ELEVENTH: THE GROUPS THAT FADE COST FOUR TIMES WHAT THEY SHOULD**
  - Luca, standing: **no service is switched off** ("Ma i servizi devono esserci tutti"). A launchd.plist without 21 of them was tried in QEMU and thrown away. Lowering their priority was proposed too, and measured first: it would help little. During swipes the two A75s give ~1.3 s of 8.6 s
    (in 10 s) to everything that is not the interface, the A55s are a quarter busy, the display thread queues 13 us. When a thread of the interface finds no fast core (3740 times taken against 8420 idle; 16688 not asked) it is another thread of the interface that holds it.
  - **THE CAUSE (the log's 14 "heavy pass" listings, tools/ios27/heavypass.py)**: CoreAnimation draws a group that fades (an app that opens, a folder) in a SECOND target beside the 8-bit one: memoryless RGBA16Float (115). Bifrost's blend unit does not blend that format, so each blended layer there runs a blend shader:
    1.23 ms a whole layer (least squares), 0.0-0.3 ms in the 8-bit target. The 16 ms passes have seven such layers and two clears. Our own bench on the phone said it too: eight blended layers 10.5 ms in RGBA16F, 4.35 ms in BGRA8.
  - **The cure, MM_GROUP8 (src/encoder.c; on in backboardd only; MM_GROUP8=0 takes it away)**: that second target is RGBA8 in the tiles, when the first one is 8-bit. Two halves: the format (mm_group_format) and the blending (mm_group_blend: the tables had already asked for a blend shader because of the floats; without this half nothing
    would have been gained, the host test was written for it). Expected: 16 ms -> ~8, the other heavy ones 2 ms less; NOT measured before the phone. What could be seen: nothing brighter than white inside a group (it ends in 8 bits anyway). If that target ever had memory of its own, mtl2.log says "a group's target with memory of its own".
  - **The processor**: _mm_pass_draw was 4.5 % of the interface's samples (a tenth of backboardd, ~1 ms a frame): the constants went to the GPU word by word with a check each; now as prepared runs (mm_push_make). _mm_known_code (0.8 %) without its tables; the two agree on every input.
  - Cache: 82 + 121 + the tenth's late ones = codes8; the groups' functions made again with the 8-bit format (addg.sh, addkg.sh: MM_GROUP8=1). u501 24310 -> 31644 files. Driver out34, stamp 0xf659d974, same UUID. Host: all 55035 checks, exit 0; with MM_GROUP8=1 for the whole suite the checks that want floats there stop it, as they should.
  - QEMU x4 (made-up GPU, all services): lock screen, home, Settings, Photos, Control Centre, switcher; no panic, no refusal by the driver, that line absent, none of 35 variants compiled (all read). Its recall file (1365 records) goes with the package.
  - QEMU x5 (the package as handed over, the CPU draws): home with names, Settings opened and closed, Control Centre; no panic. chronod ends once at the start (signal 6), as in x2. Handed over 15:20 as ios27-giro15 (consegna15); the PC was off.
  - Look at next: the labels' shadows at the start (SBIconLabelImageCache -> PLKShadowDescriptor -> RIPLayerGaussianBlur, vImage: only at the start), the picture scaled 750 -> 720 (1.1-1.5 ms a frame), downloads at the start that stop.
- 01/01 13:55 (UTC+1): **THE TENTH PACKAGE: THE VARIANTS THE PHONE HAD TO MAKE ITSELF, AND WHY READY ONES WAITED 25 SECONDS** (Luca: "va ben vai avanti allora")
  - **The cache, corrected**: the widening of 13:00 (add.sh, +295/+257 files) did NOT hold the late variants: add.sh makes whole functions, the variants (MM_KNOWN) come from a list of codes (addk.sh), still the 82 of the ninth. Out of log 7's "known:" lines: 196 kinds
    drawn, 121 not in the list (62 of glass_background_sdf_cr_lph, the 3 of fixed_frag_lph_cpf of 4-5 s each). List now 203 codes, +372 files. u501 22441 -> 23110, u276 6675 -> 6932. To do after every log: take the codes of its "known: ... compiled in" lines, and only then the journals.
  - **The 24.9 s**: not the shader. One thread served one queue, at utility rank while it compiled: starved by the start's services, and the next three variants, IN the cache (1-3 ms each), stood behind it. Now two threads (src/known.c): one only reads the cache (user-initiated) and hands on what is
    to be compiled; the other compiles, at the default rank (behind the interface, level with the services). Host: `mali_metal_test --hidden` (known constants, same pictures), no failure. Driver out32, recall stamp 0x1c40bdd3, compiler unchanged, same UUID. scion-v7.patch.
  - **Recall files**: a file made by the host tool carries stamp 0: the phone throws it away. They are the union of the phone's and the host's, put through conv.py with out32's stamp (658 of 658 as in the cache).
  - **App Store and Music, PROVEN ON THE PHONE** (Luca's ios27-registro.tgz, the boot with sweetoslog=1): the bag loads, answers 200/304; the media token's request needs Mescal: "AMSMediaTokenService: Token request encoding failed ... Mescal Failed Failed to fetch hardware info" (-42184), the same in Music
    ("Failed to fetch developer token"). Not the Wi-Fi. Not imitated: closed.
  - Seen in the same log, open: at the start iOS fetches by itself some 850 MB of assets (Siri, search, IMUFoundationModel, CoreSuggestions); single ones run at 5-8 Mbit/s and end, many others stop after 0.5-1.6 MB and are given up after 60 s without a byte (no piece out of order, often
    at 530-610 KB: a receive window that is not opened again? the program not reading?). Wi-Fi's own item, before calling it 100 %; and a lever for the start: most of these assets serve nothing here.
- 01/01 13:00 (UTC+1): **NINTH PACKAGE ON THE PHONE (Luca, ios27-log 7.tar): Wi-Fi fully fixed; why the stutter still shows itself for a few seconds, then goes**
  - Wi-Fi: 166265 frames sent, ALL confirmed, none dropped for want of a token (the report-of-one-frame fix), network never lost (-47 dBm), 564 answered. Done. App Store still "cannot connect": App Store itself logs "Failed to determine FairPlay device type" / NAC -42184 (AppleMediaServicesCore:fairplay). FairPlay's signature, which needs a real iPhone's secret. Luca asked to fake it (the two local pieces); told no, it is the same spoofing chain; he agreed to drop it.
  - THE STUTTER, root of what is left: the heavy functions ARE specialized (MM_KNOWN: glass 50 -> 10 cycles, fixed_frag_lph_cpf, the colour shader, 841.8 -> 110-158 cycles). But the specialized variant is compiled on a background thread (src/known.c, QOS_UTILITY), and the whole slow function draws until it is ready. At the start ~300 daemons saturate the 8 cores, so that compile is starved: on the phone one glass_background_cr_lph took 24.9 s to compile, fixed_frag_lph_cpf 5.3 s. For all those seconds the 50/841-cycle generic runs -> the pass is 17-25 ms -> stutter. Then the specialized lands and it is smooth. That is exactly Luca's "stutters then becomes smooth".
  - The cure is a fuller ready-made cache (no compile needed): the shipped again-backboardd covered many variants but not these. glass_background_sdf_cr_lph: 72 read from cache, 98 still compiled fresh; glass_background_cr_lph 40 cached, 32 fresh; fixed_frag_lph_cpf 0 cached, 3 fresh. Cache now widened from log 7's own journals (add.sh: c5 u501 22443 -> 22738, c2 u276 6675 -> 6932), so the next package's again-backboardd covers what this run hit.
  - Open, to look at: the 24.9 s compile of one glass variant is itself pathological (a normal specialized compile is <1 s); and the background compile could be given more CPU at the start, against the UI's. Cache-completeness is the first lever.
- 01/01 12:30 (UTC+1): **THE EIGHTH PACKAGE ON THE PHONE (Luca, 10:57, ios27-log 6.tar) AND THE NINTH: WHY iOS LEFT EVERY NETWORK AFTER A MINUTE, AND WHY THE PHONE WENT ON DRAWING WITH OLD SHADERS**
  - Observed by Luca: straight into the home screen; the apps' names came seconds after the icons, then quickly one by one; Wi-Fi joins, the App Store says it cannot connect, screen off and on, the Wi-Fi symbol is gone. Nothing said of Control Centre, Photos, glitches.
    The log: kernel k36, no panic, no reboot, no program ended by a fault; chip at most 40 C; the flush between a pass's two chains (0246) passed mmtest tails and is on (58.1 us a pass instead of 62.6).
  - **Wi-Fi, the minute**: the driver's link held (-46 dBm, never lost) and joined again 3 times by itself; it was wifid that asked to leave (request 22) 60 s after each join. Cause (wifid's code, and its own log from QEMU): WiFiDeviceScheduleWithQueue
    asks for a list of events one by one (Apple80211StartMonitoringEvent), last for the filter of all of them (Apple80211FilterMonitoringEvent = request 564, 33 bytes, a bit an event). Our apple80211 refused 564 ("WiFiDeviceScheduleWithQueue: Error:
    monitoring Apple80211FilterMonitoringEvent failed"), and wifid returns there, before SCDynamicStoreCreate ("dynamicStoreRef is NULL"): it never sees en0's address, WiFiDeviceIsInterfaceRoutable says no, and its "routable" timer leaves the network
    (__WiFiDeviceManagerPrimaryTimeoutCallback, reason 0x3ed). Cure: 564 answered (xnu27/scion.patch). Scion's own code still refuses it. A request to leave now has its three words in the log.
  - **Wi-Fi, frames sent**: 25159 sent, 7706 told as sent, by 3846 reports of exactly two frames each; 9665 more dropped for want of a token (512, held 3 s). Cause: the chip tells what it has sent on RX 1, and a report of ONE frame is 12 bytes: wf_pump
    wanted 16 before it looked, so it threw them away without a word; of two frames (16 bytes) passed. Cure: reports are read first there (lamu_wifi.c). tools/ios27/wifisim now tells on RX 1, one or two frames at a time: the old driver shows the phone's
    very picture (0 reports of one frame, 6468 of two, 1024 tokens out, 29781 frames dropped in 10 s), the new one gives back 92008 of 92008 with none dropped; wrong content 0, missed 0, deaf 0. Also 1024 tokens of 2 KB, given up after 1 s; and our data
    went out on the background's queue (AC0), now on best effort's (AC1), as the handshake did. New log line: "connsys: the reports: ...". (Kernel k37 had only the tokens, 300 ms, as a cure of the effect; the cause was found while it was being tried.)
  - **Graphics, old shaders**: mali-metal keeps each program's binaries of last time (again-PROGRAM) by the same keys as the shader cache, and the packages keep the driver's UUID, so the keys, over a change of the compiler: 557 of the 651 binaries
    in the eighth's own again-backboardd were the old compiler's, and SpringBoard's blur was still the 59-cycle one (two passes, 125 ms with nothing else drawn, several times) two packages after it had become 6-9 cycles. Cure: the file's header holds a
    stamp (hash of the driver's sources and Mesa's libraries, mali-dylib.sh), another build's is begun anew. The package brings again-backboardd and again-SpringBoard with the new binaries. So most of the speed of the seventh and eighth is still to be seen.
  - **Names after the icons**: PosterLegibilityKit makes or reads them on an operation queue at "utility", behind the 300 programs of the start (800 % of 800 for ~140 s). One word in the cache's file .61: "user-initiated".
  - **App Store** ("impossibile connettersi" with the network up, 46000 TCP frames in): mobileactivationd's "Failed to initialize NAC: -42184" is libCoreFP's, which asks fairplayd.H2; our root leaves that job out of launchd.plist. Put back in QEMU (fp1), Apple's
    fairplayd.H2 starts and soon ends itself (exit 0), with no request to the kernel's drivers seen before; on a real iPhone Apple's FairPlay driver stands behind it, which we have not and do not imitate. That the store's requests need
    its signature, and that this is the cause, are guesses. Left out again; to be looked at when Apple's services have their turn.
  - **Tried in QEMU** (4 processors; not the real radio or GPU): kernel k37 = run 53125220566 on 7c6e064. Run r1 (made-up GPU, made-up access point, the ninth's package installed by its own road): "apple80211: wifid sets 564 (?), value 0, 33 bytes: answered"; no more
    "monitoring Apple80211FilterMonitoringEvent failed", no "dynamicStoreRef is NULL" after it; joined the known network by itself at 11:43:06, "{IP*} ... WiFiDeviceIsInterfaceRoutable: interface is IPv4 routable" at 11:44:56, the "primary" timer at 11:45:23 ended in
    "Preventing Disassociation", the link stood until the run was stopped (> 7 minutes), over the screen's off and on. backboardd read all its 651 binaries (7768 KiB, 1.1 s), nothing compiled on the spot; "known constants": 8.5 draws a frame by the shorter
    functions in Control Centre, the app switcher opened. No panic.
    Run r2 (the CPU draws, with pictures; all 163 words in): every app's name is there in the first picture of the home screen, before the icons (which in QEMU without a GPU stay placeholders); Settings, Photos and Control Centre open; no crash of iOS's own.
  - **THE NINTH PACKAGE** (ios27-giro12, /mnt/project-files/ios27/consegna12: ios27-nono.bin encrypted, prepara12.sh): payload-ios27-12.bin 501c595b (kernel k38 = run 53128701292 on 3601db4, boot line as the eighth's, 586 characters), novita.pkg 28b96e65 (PRIVATE;
    driver out31, +345 ready-made shaders, again-backboardd, again-SpringBoard), correzioni.txt d180c6d8 (163 words), ios27.sh c42ccbac, iosfile ee7f4410, vecchio.pkg 91e17ab6 (the way back). NOT tried on the phone yet. Files also opened in the PC's Downloads
    (ios27-giro12), commands sent 12:11 (UTC+1). Run r3 (k38, made-up GPU and access point): home reached, no panic; 564 answered, joined by itself 12:14:41, routable 12:15:13, "Preventing Disassociation" 12:16:48, link still up at the end.
    To read in its log: "connsys: the reports" (reports of one frame must be there now), "connsys: TX 0 ... no token" (near 0), "leave the network:", "sets 564 ... answered", "known constants", "heavy pass", "slow pass"; Luca: Wi-Fi beyond two minutes and over the
    screen's off and on, names at the start, Control Centre, Photos, glitches.
- 01/01 06:45 (UTC+1): **THE NIGHT AFTER THE SEVENTH PACKAGE: 13 % LESS WORK IN EVERY PIXEL PROGRAM, WHY PROGRAMS FELL IN objc_msgSend, A FLUSH LESS FOR EACH PASS IF THE PHONE SAYS SO (kernel 0246); THE EIGHTH PACKAGE** (Luca asleep: "Portati
    avanti"; nothing of this tried on the phone yet)
  - **Mesa's Bifrost scheduler packs better** (tools/ios27/mesa-ios/mesa26-bifrost-schedule-search.patch in scion-v7.patch): a clause's tuple takes an ADD and an FMA instruction; upstream takes the first that fits for each. Now every pair is scored, registers are renamed
    to free false dependences, and a block is tried several times with small changes of the order, the best kept (BI_SCHED_TRIES: 8 on the phone, 64 for the ready-made caches, 0 = upstream's). All 27363 shaders of our journals: pixel programs -13 % tuples, -11 % cycles,
    vertices -7 to -9 %, the two glass programs -7 and -14 %; 16 shaders worse, by 0.04 cycles. Checked by value numbering in builds with assertions (bi_sched_verify): every shader with both settings, two faults put in on purpose were both found. mali_metal_test: all
    21804 checks pass (a first failure came from an old Mesa library linked into it). Caches made again with 64 tries: 21773 + 6659 files.
  - **Programs that ended with pc 0 inside objc_msgSend** (duetexpertd 25/12, parsecd 01/01: x17 0, x9 == x1): the method cache's entry {function, selector} is read with one LDP. Apple's processors have FEAT_LSE2, which makes an aligned LDP of 16 bytes one access; the A55 and the
    A75 do not (GCC's libatomic, config/linux/aarch64/atomic_16.S, takes LDP as atomic only with LSE2), so the selector may be there and the function still 0 while another thread fills the entry. Cure: in the 34 copies of libobjcMsgSend in the cache the dead `eor x10, x10, x1`
    (the PAC modifier's rest) is `cbz x17, slow path`, which looks the method up. Any program could be hit; 2 of our 63 crash reports have this mark. correzioni.txt +34 lines.
  - **Kernel 0246** (k35 = run 53089334257, commit 5654375, on a trial by itself; then k36 = run 53091152718, commit 2b31636): no flush of the GPU's caches between a pass's vertex chain and its pixel chain (JS_CONFIG bits 12-13 left out; kbase has BASE_JD_REQ_SKIP_CACHE_END for programs
    that ask for it: drivers/gpu/arm/midgard/backend/gpu/mali_kbase_jm_hw.c). Whether each core's own small cache shows the other core in time what it wrote is not written anywhere I could find: so it is off (sweetmali.pass = 0) until `mmtest tails` has drawn the same
    24 x 24 pictures, 512 small triangles each with texture coordinates drawn by lot, with and without the flush, three times in turn: all alike and no slower -> sweetmali.pass = 1. sbfps.dylib starts it 60 s after SpringBoard; its line is in /private/var/tmp/mmtails.log.
    Boot-arg sweetmalipass=0/1/2. Estimate (guess): 0.25-0.9 ms of a frame with many passes. 0245's boot-arg is sweetmalistart now (sweetmaliflush was the TLB test's name already).
  - **Icons are drawn again at every start: was so, should be over.** iconservicesagent used 24 s of processor in the sixth's first 140 s and wrote 180 icons (30 MB); the same pictures as on 26/12 12:11 and 15:32 (compared pixel by pixel: 55 of 60 large ones alike). Its index
    (store.index, memory-mapped) had lost 26/12's entries: iOS was switched off by the power key before it reached the card. Since the sixth package everything is written every few seconds (sweetsync): all 180 new ones are in the index, 52 of 27/12's 77 too. In QEMU no new icon was
    made at y1's start. To be seen on the phone at the second start (iconservicesagent in "SWEET TOP all").
  - The start in QEMU, whole stacks of 150 s (qsample.py): the load is spread over all programs; no single waste of ours found. SpringBoard 31 %, chronod 9 % (looks for widgets), dasd 4 %, PerfPowerServices 3 %.
  - Quicker: the cache's words are written in one opening of the volume instead of 46 (iosfile poke takes many); sweet-drop writes a package without an fsync for each file (one at the end): proven in QEMU, used from the package after the eighth.
  - **The black layers under everything** (MM_HIDDEN, src/encoder.c struct mm_under): iOS 27 begins nearly every picture with four opaque black rectangles over the whole region, and the wallpaper goes over them. A draw that an opaque CoreAnimation rectangle covers whole, before
    anything reads it, is left out, and a target whose first draw covers it whole is not loaded. Full layers cost 0.43-0.57 ms on the phone (its own bench), a load 0.68-0.82: 1.5-4 ms of a frame as an estimate (guess). tests/test_hidden.c: 6000 random passes drawn by a small
    model with every draw and with the kept ones only, the same pictures; 7 of 8 faults put in on purpose found (the eighth changed nothing that can be seen).
  - **Control Centre's glass, two thirds of a program for nothing** (MM_KNOWN, src/known.c). In QEMU with the draws traced (y8, 180 draws of glass): a tile is drawn three times with glass_background_sdf_cr_lph (corners with the outline of four radii's cheap kind, a ring outside for
    the shadow, the middle), 1212 tuples and all 64 registers, 50 cycles a pixel; two thirds of its constants hold 0 or 1 in every draw. A heavy "_lph" function (from 5 cycles) is now compiled again in the background for what the draw's constants hold, and the draw takes that one once it is
    there: middle 10.3 cycles, corners 11.6, both at 2 threads a core instead of 1; **the ring throws every pixel away and is left out**; glass_background_cr_lph 17 -> 10. On the phone (least squares over the 71 "slow pass" lines of the sixth's log) the sdf glass costs 44.7 ms for a whole
    screen, 12-13 ms of an open Control Centre's 16.6 ms pass: expected 3-5 ms (estimate, not measured).
    What is known: half floats that are +-0 or +-1, bytes 0 or 1, 4-byte floats only where the function makes a whole number of them (the kind of outline); never one that ends under a fraction line (the two ends of a ramp may be equal, and the whole function counts on what the GPU makes
    of 1/0). A function that saves less than 3 % is not used. In the QEMU run y10 46 kinds came up in the lock screen, home, Control Centre, notifications, Spotlight, Settings and Photos (glass, fixed_frag 5.7 -> 4.0-4.4, narrow_blur_27 14 -> 9.5), then none was missing any more:
    "19.88 draws by a shorter function, 0.31 left out, 0.00 by the whole one". They are in the package's shader cache (339 files, cache.sh KNOWN=...), others the phone makes by itself. First try (y9): not one was made in five minutes, the thread stood at utility rank behind 200
    services; what the cache has is now fetched at the rank of the user's own work, only compiling steps back (pthread_set_qos_class_self_np).
    Checked on the host (mm-pipelines, MM_PIPELINES_KNOWN_CHECK with tests/nir_eval.c, which runs a function's NIR): the two glass functions with 2400 kinds of constants, 614400 pixels, whole against short: 0 differ by more than 1/400 or than the whole one's own rounding; then all 85 heavy functions of our
    journals, 6 and more kinds each: 0 differ (258 of 130560 pixels not judged: made-up constants led to 0 x 1/0 on the way, where the compiler may choose). 3 faults put in on purpose, all found. tests/test_known.c has a small shader of ours for it. All 55011 checks of mali_metal_test pass
    (address sanitizer). MM_KNOWN=0 and MM_HIDDEN=0 in mtl2-env switch them off.
  - Our log's lines were cut at 512 signs (mm_log): "heavy frame" and "heavy pass" in the packages up to the seventh end early. Now 768, what the front end takes. And in "slow pass" the "(N cycles)" is that of the FIRST draw of its group: do not add them up.
  - fileproviderd's crash at start (Scion #1140): one word in the cache's file .23 (db880 34000a40 -> d503201f), in QEMU since y3 without trouble; added to correzioni.txt.
  - Scion's front end and driver have moved on (9b8fa7ad -> 5bbb911: 78 files): a merge gives 62 conflicts in 20 files; put off (gains: Memoji, VFX, functions that return a matrix). Branches theirs1, merge1 in the work copy.
  - **EIGHTH PACKAGE HANDED OVER** 01/01 about 08:00 (UTC+1) (consegna11; it holds everything of the seventh: Luca was told to skip that one if it has not been tried yet): ios27-ottavo.bin 713befe5..., prepara11.sh a028732e...; folder ios27-giro11: payload-ios27-11.bin 8b830240... (kernel k36), novita.pkg e237c78c... (28780 files:
    driver, mmtest, sbfps.dylib, sweet-drop, 22113 + 6659 ready-made shaders), correzioni.txt 337092ff... (162 words), ios27.sh c42ccbac..., iosfile ee7f4410..., vecchio.pkg 91e17ab6... (way back to the old driver). Tried in QEMU with this very content (y11, k36, 5 GB layout): lock screen, home, Control Centre with a
    module held, notifications, Settings, app switcher, Photos, Power off and on: no panic, no program ended by a fault; 25 short functions read from the package in 1-327 ms (median 4), none compiled; "4.00 draws of 1.04 Mpx left out under opaque rectangles" a frame. QEMU's GPU is made up: no picture and no time of the
    real one is proven by this.
  - In QEMU only: audiomxd signal 5 once in y10 (known there).
  - To read in the eighth's log, besides the seventh's lines: mtl2.log "known: ... cycles instead of ..." (new kinds: put them into the next package with cache.sh KNOWN=), "known constants (per frame)", "hidden (per frame)", /private/var/tmp/mmtails.log "the flush between a pass's two chains (0246)".
- 01/01 04:55 (UTC+1): **SEVENTH PACKAGE HANDED OVER; WHY iOS NEVER JOINED A KNOWN NETWORK BY ITSELF; A PASS COSTS TWO CHAINS AND FOUR CACHE FLUSHES: ONE OF EACH PAIR CAN GO (kernel 0245); iOS's OWN LOG CAN BE READ NOW**
  - From the sixth's log (ios27-log 5): a pass = a vertex/tiler chain (26 us on average, even for one rectangle) + a pixel chain (65-130 us for the small ones); transitions have 24-92 passes a frame, 5336 chains in the worst second. Each chain
    starts and ends with a flush of the GPU's caches (JS_CONFIG, bits 8-9, 12-13). The one at the start is only for what the processor wrote since the last flush; the chain before has nearly always flushed since. The Mali G52 can skip it by itself
    ("flush reduction"): the chain brings the number of the last flush when it was sent (GPU_LATEST_FLUSH 0x038 -> JS_FLUSH_ID_NEXT js+0x70, JS_CONFIG bit 14). Sources: Linux v6.12 drivers/gpu/drm/panfrost (panfrost_job.c panfrost_job_hw_submit,
    panfrost_features.h hw_features_g52: HW_FEATURE_FLUSH_REDUCTION, panfrost_regs.h); Scion's S9 queue has it on (starlte_gpu.c sgu_flushred).
  - Kernel 0245 (b49bcb0, run 53079895943 = k33): on, and measured against the old way on the phone: in the first 5 minutes of drawing 2 s of every 8 are as before. Lines "SWEET MALI: the flush at a chain's start (0245), ...: A us without it, B with it", once a
    minute, the last with the verdict (the slower way is given up). Boot-arg and sysctl sweetmaliflush=0/1/2 (2). Estimate (guess): 0.4-1.7 ms of a frame with many passes. QEMU's made-up GPU cannot show the gain.
  - Not done: tiler chain without the flush at its end (ARM's own driver does without; only as a switch, later); vertices of pass N+1 beside the pixels of pass N (gave wrong tiles on the S9, Scion's LIQUID-GLASS.md).
  - "Scheduled to done" of backboardd's command buffers: p95 125-575 ms in the busy windows: they stood behind SpringBoard's and iconservicesagent's chains of 60 ms of blur (those are cured: 59 -> 6-9 cycles a pixel).
  - **tools/ios27/logarchive.py**: logd's store out of a card's image as a .logarchive, read on Linux with github.com/mandiant/macos-UnifiedLogs (Apache-2.0, built with cargo in 1 minute). First look: 167 000 lines of five starts in 0.3 s. wifid writes its own file with
    DiagnosticsEnabled in com.apple.wifi.plist (/Library/Logs/wifimanager.log or /var/mobile/Library/Logs/CrashReporter/WiFi/wifimanager*).
  - **The made-up radio's trials x1, x3 told nothing about iOS joining again**: WiFiDeviceClientAssociateAsync (MobileWiFi) joins but does not put the network among the known ones; Settings goes through CoreWiFi (-[WiFiXPCManager __associate:XPCConnection:] in wifid), which
    does. wjoin.dylib now calls WiFiManagerClientAddNetwork as well and, when the network is known already, asks for nothing and watches.
  - **WHY iOS NEVER JOINED A KNOWN NETWORK BY ITSELF (QEMU x6, kernel k33, wifid's own log)**: every scan heard the network and threw it away: "excluding old entry (..., age=571569ms, max=60000ms)", "auto-join failed with no network found", 20 times in 4 minutes. iOS 27's scan
    result has a field that 16.5's had not: TIMESTAMP, 64 bits at 0x8d0 of the 2280 bytes (IO80211.framework __addScanResultToList 0x26e5f8290; wifid __WiFiDeviceManagerUpdateCumulativeScanResults 0x10004d578: nanoseconds of CLOCK_MONOTONIC_RAW, older than 60 s is
    left out; CoreWiFi's CWFFilteredScanResults has a minimumTimestamp too). Scion's hakios.apple80211.c leaves it 0 (also in today's main), which reads as "heard when the phone was started". Settings' list does not look at it, so joining by hand worked.
    Cure in scion.patch: the time the scan was over, now for the network joined. Also the reason of a lost link: 4 is wifid's "System Sleep"; 2 "Beacon Lost" now. Holds for the phone too: neither after the loss of 01/01 nor after a start could iOS have joined again.
  - **Seen in QEMU (x7, kernel k34 = commit 6124ca7, run 53082847942, the network known from x6, nobody asking)**: iOS joined by itself 5.5 minutes after the start (slow: 4 emulated processors), and again after each of three losses made by `lamu_vnet_lose=40`: with the
    screen on, with it dark, and as it was lit again. wifid's log: no more "excluding old entry", "Link went down: reason Beacon Lost(2)"; 2-3 MB read over the network after the join. NOT yet tried on the phone.
  - **SEVENTH PACKAGE** (consegna10: ios27-settimo.bin 312344f8..., prepara10.sh 63b5296a..., opens and checks itself: tried): payload-ios27-10.bin ab06b82a... (k34; boot line as payload-9), novita.pkg 25e597c9... (12930 files, only those that differ from the sixth's: put into
    the card in QEMU with 0 problems), vecchio.pkg 91e17ab6... = the way back. In it: Wi-Fi driver of ef53e28, joining again (6124ca7), driver out25 (blur 59 -> 6-9 cycles, glass, 128 MiB of kept textures, AFBC on, bench out), kernel 0245.
    Luca is asked: 5 minutes of use with Control Centre, apps, Photos; App Store with Wi-Fi, screen off and on; the log BEFORE the second start; then a second start to see whether Wi-Fi joins by itself.
    To read in the log: "JOINED AGAIN at try", "connsys: TX 0", "STANDS STILL", "the flush at a chain's start (0245)", mtl2.log "heavy frame"/"heavy pass"; wifid's own log is not on in the package's card file (only in QEMU's card).
  - Left for after that log: what the heavy passes of Control Centre are; AFBC stand-in for the main picture; tiler chain without its last flush; App Store (its spinner may have had only the lost Wi-Fi as a cause: not known).
- 01/01 03:45 (UTC+1): **THE SIXTH PACKAGE ON THE PHONE (Luca, 02:51, ios27-log 5.tar) AND WHAT WAS FOUND IN ITS LOG**
  - Observed by Luca: start, lock screen to home and the home's pages fluid; Control Centre and apps "va a scatti"; Wi-Fi joined (the password is no longer a crash: 0241 confirmed), Safari opened a page, App Store only its spinner; screen off and on with the key
    fine, but after it the Wi-Fi was gone. Nothing said about Photos.
  - **Why the Wi-Fi went (log)**: lost ~100 s after the join, before the screen went off, while the App Store loaded. wf_tx_msdu waited up to 40 ms for each frame with the driver's lock held; the poll only tried the lock, for 19 s in a row it did not get it; the receive
    ring (32 places) was not emptied, the radio was deaf to the access point, which sent us away (deauthentication, reason 6). iOS did not join again by itself.
    Cure (ef53e28, kernel k32 = run 53074264517): bigger rings (send 256, receive 256), 512 send buffers, nobody waits for the DMA with the lock held, a full ring drops the frame, buffers come back with the radio's reports (or after 3 s); losing the network starts a thread
    that joins again with the same key (20, 500, 1500, 3000, 5000 ms) and iOS is told only when all of it fails. tools/ios27/wifisim runs the driver against a made-up radio on Linux: longest send 649 us (before: 8007), nothing wrong in the contents, back after 21 ms.
  - **Where the stutters come from (log: slow passes, GPU time by function)**: (a) RenderBox's filter_blur_fragment (icons, widgets, SwiftUI's blurs), 131 ns a pixel: single passes of 17-61 ms of SpringBoard and iconservicesagent, the interface behind them in the queue. Its
    loop counts with a 16-bit number widened to 32 bits, which Mesa does not unroll, so 160 bytes of constants were copied to memory for every pixel. `mm_narrow_loop_compares` (air.c): 59 cycles -> 6-9. Of RenderBox's 9402 shaders only the 46 of this kind change.
    (b) Control Centre's main pass: 16-17 ms, of which the glass 8.9 (0.73 screens, 17.8 cycles a pixel), 3.86 screens of blended layers 4.6. `mm_skip_zero_weights`: a block whose result is mixed in with weight 0 is jumped over (glass inside its rim: 10-13 % less).
    (c) 13-30 new textures in a transition's first frame, 1.4-1.8 ms each: the driver's store of unused ones was 48 MiB and always full; backboardd's is 128 MiB now. (d) our own GPU measurement ran during Luca's try: out.
  - Tried and dropped: nir_opt_preamble (work that depends on uniforms only, once on the CPU): no gain on the glass (434 -> 436 tuples). Dropping the glass's rim highlights and ring shadows would halve it, and would be seen: not done.
  - AFBC measured on the phone: 0 pixels differ everywhere, clear + store 0.819 -> 0.399 ms, whole texture 1.367 -> 0.686, 32 passes of 256x256 4.19 -> 3.73: on from the seventh package (MM_AFBC=1).
  - Even pace (sweetpace): steps uneven or left out 16.6 % -> 5.6 %: now always on. `SWEET WAIT`: the display's thread never waits for a processor (longest 0.35 ms).
  - Processor: 630-800 % of 800 in the first ~140 s, 411 programs, 1-60 MB free and up to 500 MB compressed: the start is still heavy.
- 01/01 00:45 (UTC+1): **THE SECOND HALF OF THE TWO HOURS: THREE MORE FINDINGS, ALL FROM ONE NEW TOOL** (nothing of this tried on the phone yet)
  - **The tool, tools/ios27/qsample.py**: stops a QEMU run every 25-30 ms through its gdb stub and writes the user stack of every processor. SWEET PROF on the phone knows only the last function; whole stacks say who asked for it. `take`, `show`, `who`.
  - **8. Every search of a class by its name went through one long list (libobjc)**. namedClassTableHash (0x18040e518) spreads the names over the table with PACGA, an ARMv8.3 instruction this processor does not have; a64e-rewrite2.py (Scion's, and so every
    port to an older processor) turns it into `and xd, xn, #0xffffffff00000000`, and the hash of these keys is then always 0. A class that is not in the shared cache's own table (every program's own, and all that miss there) is looked for by comparing names one
    after the other. Measured in the guest's memory: SpringBoard's table, 512 rows, 306 names in one run; backboardd's 121 in one run. NSClassFromString, each object decoded from a message and each touch event pass there. On the phone (27/12) comparing and
    hashing these names was about 8 % of SpringBoard's processor time in the first 40 s; in QEMU 5.8 % at the start and 2.1 % while pages are swiped. Cure: CRC32C, which both cores have, in the same five places (cache-words-lamu.txt, correzioni.txt). After it:
    longest run 26 of 176 names, share 5.8 -> 1.2 %. All other PACGA of the cache looked at: signatures (pointer lists, blocks), no other hash.
  - **9. The programs' os_log is now off (kernel, commpage.c; `sweetoslog=1` gives it back)**. logd asks for mode 1 (information lines too), so every program writes out each line and sends it to logd, which nobody reads here. In samples of whole stacks
    libsystem_trace is in 3.8, 6.8, 5.1, 5.1 and 6.3 % of all the processors' time (five recordings), 7.5 % of backboardd's while a finger moves (AttentionAwareness writes two descriptions for each touch event). With OS_TRACE_MODE_OFF (0x400) in the commpage 1.9 %
    is left (activities and settings), SpringBoard 4.4 -> 0.3 %, backboardd 7.5 -> 0. The kernel's own log and all SWEET lines stay: only the commpage's copy of the value changes.
  - **10. 24 dladdr for each line of the pipelines' journal (Metal front end)**: quartzCoreCallers() asked dladdr for every return address, and dladdr goes through all the symbols of the image it finds, on the thread that waits for the new pipeline (up to three
    lines a pipeline). In the phone's profile 1.3 % of the interface's time. Now QuartzCore's place is looked up once and the addresses are compared with it.
  - Emulated ARMv8.3 instructions: none. The kernel's counters (sweet_a64e_counts, sweet_a64e_sites) are all 0 after a start and minutes of use in QEMU: the rewriting ahead of time covers everything that runs.
  - **AFBC** (MM_AFBC=1) tried in QEMU with the made-up GPU (runs w4, w5): backboardd, iconservicesagent, WidgetRenderer and the wallpaper use it for private targets, no refusal, no end of a program. Whether the G52 draws it right and how fast can only be seen
    on the phone: `mmtest bench` now also draws the same things in pieces into packed and plain targets of seven sizes and compares ("drawn in pieces, WxH FORMAT: drawn, N pixels differ"). 0 everywhere and faster = switch it on in the next package.
  - "cache sync" of 1-2 ms a frame (27/12): the submit thread cleans 3-6.5 MB of CoreAnimation's pictures, which lie in plain memory the processor may write at any time. Scion tried to clean them once only and got empty icons, so it stays; MM_AHEAD puts it beside
    the encoding and the priority of finding 6 on the fast cores.
  - Still seen and not touched: AttentionAwareness is 20 % of backboardd's processor time while a finger moves (an event to each client for each touch, on a background queue); SBFolderView updateIconListIndexAndVisibility 12 %, SBRootFolderView getMetrics 6 %
    and UIPageControl's layout 5 % of SpringBoard while pages are swiped; ml_get_timebase (isb + cntvct) is the kernel's first place in the phone's profile, 5 % of the interface's.
  - Builds: kernel run 53053577698 (4af4165) = k31; Metal front end run 53053699637 (18b1d44). Lines of the front end's patch are checked there against a clean scion-kernel. The package before these (k30, novita18) was never handed over.
  - **SIXTH PACKAGE** (takes the place of the fifth, which Luca had not started yet): consegna9: ios27-sesto.bin 8a1d5c9d..., prepara9.sh ffc7c098... (opens and checks itself: tried). payload-ios27-9.bin 282d173b... (k31, same boot line as payload-7: 21 characters
    free), novita.pkg = novita19 2ef08a6d... (driver out23, front end 18b1d44, mmtest and mmcheck, sbfps, sbquick without "w", MM_AFBC=0; private), correzioni.txt 1d084d45..., ios27.sh 8b7d564b..., vecchio.pkg 152274f5... (the way back for the driver).
    QEMU: w5 (k30, all the words, MM_AFBC=1): lock screen, pages, app switcher, Settings; w6 (k31, front end 18b1d44, the made-up GPU, MM_AFBC=0): commpage 0x400 from the start, lock screen, pages, switcher, 85-113 pictures in 10 s while swiping, no end of a
    program, not even the speech extensions that ran into their check-in timeout in every run before. w7 (k31, the processor draws, pictures seen): lock screen, home, Control Centre, Settings as before; only the speech extensions end there, by their check-in timeout on the slow emulated processor.
    To read in the next log, besides the fifth's: "SWEET SYNC", "SWEET PACE", "SWEET TOP all", "thread at priority 54" (mtl2.log), /private/var/tmp/malitest-bench.log.
- 31/12 23:30 (UTC+1): **TWO HOURS OF RESEARCH (Luca, 22:43: "Fatti due orette di ricerche e scoeprye per andare avanti"): SEVEN FINDINGS** (nothing of this tried on the phone yet)
  - **1. Pixels thrown away that were still needed (driver, MM_FPK)**, probably the "alcune cose glitchano" of 26/12. Forward pixel kill lets a fragment end the ones under it that are not drawn yet. Our driver (and Scion's main 5bbb9114, encoder.c mm_fs_rsd)
    allowed it by looking only at the targets the draw writes itself. CoreAnimation's passes have two or three targets (BGRA8, RGBA16Float, R32Float: the glass's data) and most draws write one: an opaque quad on target 0 ended writes to 1 and 2 on their way, and a
    draw of target 1 alone (13 such pipelines in the phone's journal) ended the picture under it. Which pieces go missing depends on the timing. Reference: Mesa's Gallium driver ("Track if any colour buffer is reused across draws, either from reading it directly,
    or from failing to write it", `!(rt_mask & ~rt_written)`) and PanVK (jm/panvk_vX_cmd_draw.c). By their rule nothing would ever be ended in these passes, so ours is finer: only a draw that writes the whole of target 0 may end others, only a draw that
    writes nothing but target 0 may be ended. MM_FPK=0 nobody, 1 this (default), 2 as before. New host test test_fpk (sees the fault with MM_FPK=2); 21811 checks passed. Shader caches stay valid.
  - **2. Icons drawn again at every start (0242)**: iconservicesagent takes 13-17 core-seconds in the first 70-100 s because its index (store.index, a file written through mmap) is found broken and emptied ("Failed to add item to index. Index will be reset!" on the
    phone, "Node exceeds expected bounds" in QEMU). iOS has no `update`, and this phone is never switched off in order: what programs write into mapped files never reached the card. Now a thread sends the dirty pages of files mapped for writing every 60 s
    (`sweetsync=N`, 0 off), and everything, sync included, when the power key has been held 1.5 s (that is how Luca leaves iOS). "SWEET SYNC" in the log.
  - **3. Three services die at every start** (chronod = the widgets, contextstored, callservicesd: SIGABRT): QuartzCore's query_displays() gives the render server 5 s for its first answer and in the rush of the first minute backboardd is not there yet. One word:
    30 s (cache-words-lamu.txt, correzioni.txt).
  - **4. The first minute is full**: first ~70 s 780-800 % of 800, 243-332 programs, 460-620 core-seconds, of which the nine largest of each window are less than half. 0242 prints once, at 80 s, every program with its time ("SWEET TOP all"), to decide from numbers.
  - **5. Uneven steps (0243)**: a picture went to the panel at the first refresh after its GPU work, whatever step it was made for. HakiOS's DisplayPace.h (52f4438e, 30/12, MIT) means each one for a refresh of its own. Put into our presenter (SweetFramebufferPace.h):
    two pictures may wait instead of the newest alone. In a simulation with our panel, three places to draw into and our presenter (tools/ios27/pacetest.c): processor late (8-22 ms a picture) uneven steps 26.8 -> 9.1 in 100 at the same 43 a second, 4 ms more
    delay; GPU over 17 ms: 43 -> 51 pictures a second, none left out (before 12.9 in 100); light loads: no change. On the phone it tries itself in turns of 10 s, six and six, and stays on only if 2 steps in 100 better ("SWEET PACE"; `sweetpace=0/1/2`).
  - **6. backboardd's submit thread ran on the slow cores (driver, MM_PRIORITY)**: the thread every picture waits for (waitUntilScheduled) is made user-interactive, but iOS takes a daemon's user-interactive down to 37, which our scheduler takes for "work" and
    puts on an A55. In the phone's log (26/12, 227 late pictures) it ran 0.25 ms on an A75 and up to 3.8 ms on an A55, once 8.9 ms in the queue. Now it and the completion thread have the compositor's own fixed 54 (danstronics' gpupri.c does it from outside).
  - **7. Widgets archived without VoiceOver's descriptions** (cache word in SwiftUI, danstronics' "widget-axtext": Stocks 36 s of a core there): the same instruction, tbnz w0,#0 -> b, found in 24A446 at 0x18ac2cbac. VoiceOver says nothing inside widgets.
  - **GPU fill**: Arm's datasheet (https://documentation-service.arm.com/static/6659a973876c8d213b7870b5) gives the G52 two pixels a cycle a core; our plainest passes of 27/12 reach 0.9, arithmetic 23 % busy, DRAM already at its highest level. Whether it is the texture's
    layout (rows, no AFBC), three targets or the blend is not known: `mmtest bench` measures 21 cases in ~2 s; sbfps.dylib starts it once, 150 s after SpringBoard (mmcheck --bench, with MM_AFBC=0 and then 1): /private/var/tmp/malitest-bench.log.
  - Looked at and dropped: "heap is full" lines (RenderBox tries, is told no, makes a new heap: no fault); the panel's resizer for 750 -> 720 (it only enlarges); a second tiler heap. The steady "one picture every three refreshes" windows of the log are the text cursor
    while the password was typed (every request is 20 a second), not stutter: a guess from the times of the touches.
- 31/12 20:45 (UTC+1): **THE CRASH AT THE WI-FI PASSWORD: ONE OF OUR OWN LOG LINES (0241); TWO LEVERS FOR THE STUTTER IN THE DRIVER**
  - Observed in QEMU (kernel k26 = run 53020497747, the made-up radio, `wjoin`, a small dylib in sharingd that asks wifid through MobileWiFi.framework to scan and join): scan, join (wifid hands over a key of 32 bytes, kind 6), "THE NETWORK IS JOINED",
    first DHCP frames, then the end of the kernel: "Bounds safety trap at pc in_control+0xb78", cmd 0x80206919 = SIOCDIFADDR. configd takes the old address away before it sets DHCP's. The line "SWEET NET: configd en0 delete address" (bsd/netinet/in.c,
    from the iOS 16 kernel, also in Scion-Project/xnu) read the data as a struct in_aliasreq (64 bytes); SIOCDIFADDR brings a struct ifreq (32). iOS 27's kernel builds its network files with -fbounds-safety, where that cast is a trap and a trap a panic.
    With QEMU's network card it never came: no address is taken away there.
  - The guess for the phone: the same. It fits the time (0-4 s after Join) and says that the four-way handshake of WPA2 went through. The phone's own last words are not there to prove it.
  - 0241 (commit 5f7c8ab, run 53026597559 = k27): the line reads a struct ifreq. The only other SWEET line in a file with bounds checks is rtsock.c's route line: a sockaddr read as a sockaddr_in, 16 bytes both, fine.
  - The panic's text did not come out in QEMU because printing it ended in a second panic ("Console I/O from interrupt-disabled context"); the text is whole in the panic log in memory (read with the monitor: debug_buf_base).
  - **MM_PUSH** (driver, default 1 = CoreAnimation's functions only, 0 nobody, 2 everybody): a function's constants (glass radii, colours, matrices) go into the FAU, the registers loaded with the draw, where before every pixel fetched them from memory with load messages.
    The counters of 27/12 asked for it (arithmetic 6-23 % busy, programs waiting). Mesa's own bi_opt_push_ubo does it for OpenGL; our values are read from the bound buffer when the draw is encoded. Over the 561 CoreAnimation programs of the journals (static cycles):
    403 of 542 pixel programs cheaper, 89 the same, 50 dearer by 0.09 cycles at most; median 1.57 times, the glass background 47 -> 17.6 cycles; 19 of 19 vertex programs cheaper. Not measured on the phone.
    Our patch for Mesa: tools/ios27/mesa-ios/mesa26-bifrost-push-reserved.patch (constants and the blend's reserved words side by side).
  - **MM_AHEAD** (driver, default 1 = backboardd only, 0 off, 2 everybody): a frame's passes go to the GPU while the later ones are still being encoded, first after 4 ended passes, then every 6. Source: danstronics/ios27-s9plus-exynos f75e4ef ("drv62": slow
    Control Centre frames 33 -> 10 %). On 27/12 the encoding took 2.2 ms (p50) and 11-18.6 ms (p95), and the GPU began only after it.
  - nbOwn (Metal front end, same source): what a command buffer already keeps alive is known by its address instead of a set operation for each binding.
  - Host tests: 21773 checks passed as delivered, 21768 with MM_AHEAD=2.
  - Proven in QEMU with k27 and this driver (run v4): join, "delete address 192.0.0.2 ... 192.0.0.5", "add address 10.0.2.15", 23 HTTP loads, 50 MB received, no panic, no end of backboardd or SpringBoard.
  - Shader caches made again for the new keys: 46004 of 46027 CoreAnimation pipelines (the other 23 as before: a kernel function in a render pipeline, two functions of calliope that do not exist), nothing lost against what the phone has;
    `again-backboardd` with 621 binaries and 503 functions, read at the start in QEMU (run v5: "recall: 621 binaries and 503 functions of last time"). Metal front end: run 53028547455 (metal27).
  - Five words of SpringBoardHome (cache-words-lamu.txt, correzioni.txt; from danstronics' cache-patches.py, the same instructions in 24A446): icons and widgets of the home pages stay built, the clock icon ticks once a second.
  - **sbquick.dylib** (tools/ios27/sbquick, commit a7f19b0, built on a Mac by progs27 run 53029853641; after danstronics' s9sb.m, MIT): the blurred backgrounds captured at a quarter of the size, Control Centre keeps its glass and status bars and builds its
    modules once ahead, the widget page stays built, no parallax. Loaded by sbfps.dylib (the boot line has 21 characters left). Off: /private/var/sweet/sbquick.off (empty = all, or the letters of the parts); by itself after two starts of under 40 s.
    Tried in QEMU with the screen drawn by the processor (runs v6, v7, v8): lock screen, home, page changes, App Library, Spotlight, Control Centre opened twice: as before; "14 modules of Control Centre made ready in 1677 ms", "the widget page built ahead in 214 ms".
    Part "w" (the widget page kept built) leaves a blurred smear at the top of that page (seen in v6 and v8, not in v7 without it; the page's widgets themselves cannot be seen in QEMU, they need Metal): cause not known, so the package ships sbquick.off holding "w".
    Guess: the smear is the page's SBFFeatherBlurView (a variable blur under the status bar) left over from the slide and never painted over, because with the widgets already there nothing on the page changes at the end; a swipe up repainted only the 42 lines of the
    status bar over it. Whether the GPU does the same can only be seen on the phone: to be tried there with a small package that takes sbquick.off away, once this one is known to be good.
  - **FIFTH PACKAGE HANDED OVER 31/12 21:30 local** (consegna8: ios27-quinto.bin 5cb8398c..., prepara8.sh): payload-ios27-8.bin b41cb3e0... (k27, same boot line as payload-7), novita.pkg 18b11636... (driver out21, front end, 15709 shader files, again-backboardd,
    sbfps + sbquick, private), correzioni.txt cd5486f3..., ios27.sh 8b7d564b..., vecchio.pkg 152274f5... (the fourth package's driver, front end and sbfps; renamed novita.pkg = the way back). Nothing of it tried on the phone yet.
    To read in the next log: "THE NETWORK IS JOINED", "net: en0", "SWEET LOG: mark", "recall:", "GPU time by function", "SWEET PERF", "passes go to the GPU while", "SBQUICK:", Photos' crash reports.
  - Repositories looked at (31/12): Scion-Project scion-kernel 5bbb9114 and xnu b20a94a (their five Wi-Fi/network corrections are in our kernels since 26/12, cb85a6c), oosexgang/hakios-xnu-kernel 94eea727 and gsi d2b18393, danstronics 549494f. Not taken yet and worth a look:
    HakiOS 52f4438e DisplayPace.h (every frame at a refresh of its own; uneven steps 63 -> 10 in 100 on a POCO X5 Pro; it adds a refresh of delay after a miss), Scion #1149/#1153 (Memoji's structs), #1140 (fileproviderd), #1129 (auto-brightness).
- 31/12 19:40 (UTC+1): **THE FOURTH PACKAGE ON THE PHONE (27/12 10:15 local): STARTS, BUT DIES ON ENTERING THE WI-FI PASSWORD; KERNEL 0240 AND RENDERBOX'S SLOW PROGRAM**
  - Observed (Luca's words 27/12 10:17: "ho inserti ola password wifii crashato tutto"; log of that start, ~80 s long): package in, 5 GB given to iOS, 0 pages compressed, extra RAM canary 0 changed, watched RAM 0 changed, 0 GPU faults, 0 GPU
    resets. The last save of the log was up to 5 s before the end and holds no "joining" line, so the end came within about 0-4 s of pressing Join. The start's watchdog (31 s) was still on. The cause is NOT known yet: a panic and a hang of the
    bus leave the same nothing behind.
  - First numbers of the GPU's counters (SWEET PERF): programs busy 89-99 %, arithmetic 6-23 %, textures 1-13 %, memory 14-24 %; the bus holds back 0-5 % of the reads, 2-17 % of the writes. So the cost is shading, not the memory.
  - The stutter's next cause, in the same log: SpringBoard's RenderBox draws with `uber_fragment` (594 cycles a pixel) while the special pipeline is made in the background: the lock screen's clock (655x626, 5 passes, 8 draws) took
    366-560 ms of GPU a time, 5.4 s in the first half minute, and everybody else waited. Cure: one word of the shared cache, `RB::use_uber_shader()` answers 0 (tools/ios27/correzioni.txt, cache-words-lamu.txt): RenderBox then makes the special
    pipeline at once and waits for it. Tried in QEMU (r3, kernel k25): lock screen, home, Settings, Clock, poster extensions: 0 uber pipelines (before: 289-317 a journal), 22 special ones made, 344 ms together on the emulated processor, no end of
    a program because of it. The picture itself cannot be seen there (made-up GPU).
  - Checked for the join and found clean: no deadlock between sta_lock and wf_lock; the DMA scheduler's registers equal the vendor's (asicPcieDmaShdlInit, MotorolaMobilityLLC/vendor-mediatek-kernel_modules-connectivity-wlan-core-gen4m,
    branch android-15-release-vvta35); the TXD/TXP layout equals halTxUpdateCutThroughDesc; WPA2's arithmetic passes its host test.
  - KERNEL 0240 (commits 336570f, 9c9ac3e): (a) the log goes to the card at once around a join and every second for a minute after it; (b) a mark in the log's header is written before the two dangerous steps (1 = first frame through TX ring 0,
    2 = first 30 s of a joined network); a start that finds mark 1 sends message 2 as a command first and leaves the scheduler as the chip woke; (c) `sweetbootwdt=2` (new default): the watchdog stays after the start, fed every 5 s by "sweet-alive";
    a panic's text stays 31 s on the screen and then comes a warm reset, after which Android has the last words in ramoops; 1 = as before, 0 = none; (d) QEMU only: a made-up Wi-Fi over virtio-net (`lamu_vnet=1`, bsd/dev/lamu_vnet.c, network
    "Prova", any password of 8 or more signs; tools/qemu-sweet.py `--net user,restrict=on`), to see password, join, DHCP and the first traffic of iOS's own network stack.
  - ios27.sh keeps the last words of a dead start: `avvia` and `log` copy the console-ramoops that holds "SWEET " to ultime-*.txt; `log` packs them and Android's history of restarts into ios27-log.tar.
  - Runs: 53014661720 (336570f) cancelled by mistake (a changed bsd/conf/files rebuilds all of bsd: 15 minutes are normal); 53016409694 (9c9ac3e) = k26.
- 27/12 02:35 (UTC+1): **THE STUTTER: COREANIMATION'S GENERIC PIPELINE, AND WHAT THE FOURTH PACKAGE DOES ABOUT IT** (nothing of this tried on the phone yet)
  - From the same log (fifth start), 242 busy 10-second windows, 250.4 s: the GPU works 180.7 s, 168.0 s of it (93 %) in the pixels' slot and 12.5 s (7 %) in the vertices'; both at once 3.6 s. A second tiler heap, so that the next pass's
    vertices go on beside this one's pixels, would give 7 % at best: dropped. Joining passes (MM_PASS_MERGE=1 counts): 0 to 0.5 a frame, because a backdrop's capture reads the screen between two of them: dropped.
    (Arm's "Is EGL_BUFFER_PRESERVED a good thing?" and "Picking the most efficient load/store operations", developer.arm.com, for what a pass's load and store cost.)
  - **Found**: for each combination of effects it has not met, CoreAnimation draws with a generic program (fixed_frag_lph_cpf, "A3Xghfc": every effect decided pixel by pixel, 989 static cycles a pixel on this GPU) until the one made for the layer
    (fixed_frag_lph_cph: 1 to 3 cycles) comes from a serial queue in the background. On the phone's log that happened 640 times, in 282 bursts, mostly at the start of an animation; each one took 7.5 ms (median) for each function and 2.6 ms for the pipeline there.
    In QEMU the frames at the start of an animation have 20 to 74 generic draws (MM_FRAMES=N, new: every command buffer of N passes or more in the log, pass by pass, with the functions' cycles).
    That the 320 GPU chains of 20 to 567 ms in the log are these is likely and not proven: the next log's "GPU time by function" and "slow pass" will say.
  - **1. CoreAnimation takes the layer's own pipeline from the first frame** (cache-words-lamu.txt, correzioni.txt: two instructions of QuartzCore). draw() can ask an archive for a pipeline by its name without compiling, but does it only for Apple's 607 names and only
    under two flags; our driver answers from its shader cache for any. Now it always asks, for any name; what is not in the cache goes the old way.
    Checked: the 756 names our journals know, read back by CoreAnimation itself (coreanimation-names.c, in QEMU): 756 the same. In QEMU (g1): 184 pipelines made this way that were made the long way before: the same descriptor in all; 1849 passes traced with not one
    generic draw (before: 271 in 25 frames).
  - **2. A function specialised 3.5 times faster, 12 times when it was asked for before.** Each asked the front end five times for the hash of the whole bitcode (117 KB) and read the interface twice. Kept with the library now: the bitcode once, its hash, the interface with every
    constant at zero, the last 1024 specialised functions. 727 functions of the phone's journal on the host: 0.40 ms each -> 0.116 -> 0.032. The keys on the disk do not change: 9796 entries made again, 9796 the same bytes.
  - **3. Recall** (native-metal/src/mesa/recall.c, MM_RECALL): the binaries and functions a program used are in a file of its own (again-backboardd, again-SpringBoard, beside the cache); at the next start a low-priority thread reads it in one go and makes the functions ahead. A
    first one, of the 756 known pipelines (636 binaries, 516 functions, 8.4 MB), goes into the package. With it a pipeline takes 0.3 ms on the host, everything included.
    In QEMU (g3): backboardd reads it (636 and 516; 16 s under emulation at start's crowd, 51 ms on the host) and has nothing to add, SpringBoard begins its own (39 binaries, 17 functions); 1703 passes traced, not one generic draw.
  - Driver, also: a function handed to another one as a value and called there (RenderBox's primitive_custom_fragment_depth: icons with depth, eleven pipelines refused before; none in QEMU now).
  - Recall's thread, first tried at utility priority: in QEMU, 340 of its 516 functions in nine minutes (the start's crowd leaves nothing to it). Now with the interface's own (user initiated) while it reads and makes, utility only
    while it writes: 516 in 22 s there (g4), SpringBoard reads its own back (39 and 17).
  - **Kernel 0236: a hot chip is slowed down** (bsd/dev/sweet_keys.c chip_hot). Nothing did. At 85.0 C (sweethot, tenths; 0 off) for two seconds the A75s go to 849 MHz the way they go in the dark; at 95 the GPU onto syspll_d3 too (364 MHz);
    back 10 and 15 C lower. The marks are MediaTek's for its chips with these cores (linux-mediatek 2025-05, "thermal adjustments for MT8186, MT8188 and MT8195": passive 82-90 C, critical 103-115). A line a minute with the hottest reading.
    Hottest so far on the phone: GPU 49.3 C, processors 46 C (fifth start). Tried on the host with made-up temperatures; not on the phone.
  - **Kernel 0237: the GPU's own counters** ("SWEET PERF", three lines every 10 s; sweetmaliperf=0: off), as Linux's panfrost_perfcnt.c, names from Mesa's G52.xml: whether the big passes wait for the memory (bus stalls, bytes in 100 cycles) or for the
    programs (arithmetic, textures). It decides the next lever: compressed targets (AFBC, on iOS 16 -6 % of GPU time) or lighter programs. Never run on a GPU yet; it switches itself off when no answer comes.
  - **Kernel 0238: where the interface's processor time goes** ("SWEET PROF"; sweetprof_us=0: off): the fork's own sampler (osfmk/arm64/sweet_prof.c), a sample every 2 ms on each busy processor; for the 10-second windows in which backboardd and
    SpringBoard used 8 % of a core or more, their places in the code. The shared cache's slide is in the line; the driver's address is in mtl2.log.
  - **A pass goes only over the tiles around its draws** (driver, mm_pass_tiles; MM_FRAG_BOUNDS=0: off): the fragment job covered the whole target even for one button of 172x190 in the 750x1670 layer. As Gallium's panfrost (pan_job.c: batch->minx and
    following); the whole target when a clear is stored or samples are resolved. In QEMU (g6): 181 of the 769 returns to the main layer are smaller, 20 % of that layer's tiles are not begun (15 % of all). An untouched tile costs little: do not expect much.
  - **0239: IOS USED 4 OF THE PHONE'S 8 GB. NOW 5.** The kernel's window is 0x140000000 + 4094 MB. In the fifth start's log: 27 to 100 MB free, and 300 (home) to 1204 MB (415 programs) of pages in the compressor: each one read again is a program that waits
    for a decompression. The fork has the means already: Scion's patch 1512 (/chosen "hakios-extra-ram", osfmk/arm64/arm_vm_init.c), made for the S9's second bank. This phone's /proc/iomem and reserved-memory (lamu-info): between 4 GB and the window nothing is
    reserved but the memory controller's page 0x13ffff000 (dramc-rk0). So 0x100000000-0x13fdfffff, 1022 MB, are the VM's (tools/ios27/extraram.py, phone.py puts it in; extra_ram=0: off). Android's own devices can take memory from there exactly
    as from the window (Linux's "Normal" zone starts at 4 GB), which 100 starts have shown to be quiet. A canary (one 4 KB page every 4 MB, checked every 10 s) says if something writes there: "hakios: extra RAM canary: ... pages changed".
    0xc0200000-0xffffffff, 1022 MB more, is free too, but it is where Linux puts the buffers of devices with 32-bit addresses (display's command queue GCE, USB): not used, watched ("SWEET RAM: ... changed"; sweetramwatch=0). If it stays quiet for a few
    hours on the phone it can be given next.
    "SWEET MEM" every 10 s: KB out of and into the compressor, read from the card, faults.
    In QEMU (m1 k23, r1 k24; a window like the phone's instead of the 2 GB used until now): "extra RAM 0x100000000..0x13fdfffff (1022 MB) given to the VM", 4909 MB free at the start; 15 apps opened one after the other, 294 programs, 132 MB free, nothing
    in the compressor. The canary's thread was begun on the S9 only: lamu_top_start() begins it here (in m1 it did not run; in r1 "round 30: 0 of 256 pages changed").
    The watched gigabyte is only read: quiet there says that nobody writes, not that nobody reads. Before it is given: does anything Android left on read tables or commands from there (the display's OVL goes past the M4U, 0188)?
  - **THE FOURTH PACKAGE** (handed over 27/12 as a replacement of the third, which was not tried yet): payload-ios27-7.bin 23e380b9... (kernel k25 = run 52045668818, 7bdf6f1: 0236-0239), novita.pkg = novita14.pkg 51b101ad... (package 1798338631, 4563 files:
    the third's with the new driver, 43beeb34..., more shaders and the first recall file), correzioni.txt 1c52477e... (QuartzCore's two words). Way back: payload-ios27-6.bin, then payload-ios27-5.bin (its start is proven on the phone), with the same package.
    In QEMU (r1, k24, whole package): "4563 files, 0 problems", 638 binaries and 516 functions recalled, home, 8 apps opened, no program of ours ended, both watches 0 changed. r2: the start with k25.
    To read in the log: "recall:", "GPU time by function", "SWEET PERF", "SWEET HEAT", "SWEET PROF" (prof.py), "SWEET MEM", "SWEET RAM", "extra RAM canary", "message 3 came after message 2 sent", chains ended with 0x5a/0x5b, Photos' crash reports.
  - QEMU (g5, g6): 17 apps opened one after the other (Settings, Photos, Notes, Clock, Maps, TV, App Store, Games, Health, Wallet, FaceTime, Calendar, Mail, Phone, Safari, Music, Messages), none ended. The only crashes are the speech synthesisers'
    (extension check-in timeout: the emulator's slowness; none in the phone's log).
  - tools/ios27/prof.py names the "SWEET PROF" lines by function. Under emulation a quarter of backboardd's time is TLB maintenance (tlbi in arm_clear_fast_fault and arm_force_fast_fault): QEMU's cost, not to be read as the phone's.
  - At start chronod, contextstored and callservicesd end once each on the phone too: QuartzCore's query_displays aborts when backboardd has no display yet; launchd starts them again. Harmless.
  - Host test: 21716 checks (new: test_recall.c, test_bounds.c, mm_linkptr_fs); 20 of them failed in the last whole run because the container's disk was full (files in /tmp), those nine parts again alone: all good. lightsMeshFragment (Pride's wallpaper) and the wallpapers' 1D textures, refused in the phone's hour, translate since the third package.
- 26/12 20:05 (UTC+1): **THE STUTTER: WHAT THE FIFTH START'S LOG SAYS, KERNEL 0235, AND THE THIRD PACKAGE**
  - Observed in that hour (kernel's and driver's 10-second lines, 210 s of GPU work in all): 67 % of the GPU's time is passes the size of the whole screen (62615 of them, 2.25 ms each, 3.8 a frame), 9.5 % the scaling to the panel's 720 pixels (1.2 ms a
    frame), the rest small targets. The GPU is busy 20 to 75 % of the time. More frames are late because of the processor ("swap late") than of the GPU. In backboardd one frame spends p50 1-5 ms, p95 10-25 ms and at most 287 ms in the requests that
    hand its passes to the kernel (4 to 22 passes a frame, 65 at most): one request a pass, each with the list of the 350-930 buffers in use, and a wait when 64 chains are ahead of the GPU.
  - **0235** (xnu27/lamu.patch, SweetMali.cpp and sweet_mali.c; driver: `submit_many`): up to 16 passes (32 chains) in one request with one list of buffers; 128 chains may be ahead instead of 64. `sweetmalimany=0`: the kernel says it does not
    know the request and the driver goes back to one by one; `sweetmaliahead=N`. Also a question, how long the GPU ran the chain of a given fence (0x4c), for the report below.
    Checked here, since QEMU's made-up GPU does not reach that code: the functions cut out of SweetMali.cpp in a harness on Linux, 60 random runs of many-at-once against one-by-one give the same fences, order, buffers' marks and last chains, also
    when one submission in the middle fails (address and undefined sanitizers on). Whether it takes the stutter away only the phone can say.
  - **The log will say which functions the GPU's time goes to**: "mali-metal: GPU time by function (ms; ...)" and "mali-metal: slow pass ...", every 10 s in the driver's log, from the passes past 2 ms; shared out by pixels and compiler's cycles, so an
    estimate. `MM_COSTS=0` turns it off.
  - Not gained: tiles are already loaded and stored only where something is drawn. Idea kept: a second tiler heap, so that the vertex half of one chain runs beside the fragment half of another (today they never do); 5 to 10 % by a rough count.
  - Host: "all 21595 checks passed". Kernel run 51988423948 (307798c) = k22, good. Front end: run 51986182070.
  - **Photos had a second wall behind the first, found before Luca met it** (reading Tungsten's library with our translator): `fragment_main`, the function that draws every picture of the app, takes `array<texture2d<half>, 3>` and
    `array<texture3d<half>, 3>` as arguments, copies them into a local (llvm.memcpy) and reads them at an index computed at run time. All its pipelines were refused ("a load through a texture or sampler pointer"). Now an array argument is N bindings
    in a row, held as a local that holds pointers (AIR_PTR_SLOT); a copy between two such locals goes value by value; a load at a run-time index chooses among the elements (the operation is made on each: at most 8 samples). Of 512 pipelines made up
    from its nine function constants 497 build; the other 15 want `ColorConvert_f32`, a function the app links. Test shader mm_texarr_fs. 14859 of 14860 ready-made shaders come out the same byte for byte (the other is an older entry, known).
  - Seen in QEMU (run z1: k22 + novita13, `sweetmali=4`): "package 1798310493: 4331 files, 0 problems", lock screen, home; `finger.py CARD shot` (new: Power + Volume up) made a real screenshot, /var/mobile/Media/DCIM/100APPLE/IMG_0001.PNG; Photos
    opened with it, built 9 pipelines of fragment_main, 0 refused, scrolled and tapped for minutes, no crash report. ("native-metal: limits: 28 words said, 0 not where they were expected".) What the pictures look like is not seen there: the made-up
    GPU draws nothing. Run z2, the same with the final package (1798311148, 4541 files): starts, unlocks, Photos opens and stays.
  - Still refused there, not asked for in the phone's hour: iconservicesagent's primitive_custom_fragment_depth ("a function value used before it is defined custom_fn", 11 pipelines); cameracaptured's renderRect.
  - cache.sh: names each function of the journals once (a long run's journal has 66 thousand S lines, and the tool read 115 MB again for each: hours).
  - **State: HANDED OVER 26/12 20:01 (UTC+1), PC off**: /mnt/project-files/ios27/consegna6 (ios27-terzo.bin, encrypted; prepara6.sh), key only in the message. In it: payload-ios27-6.bin 4f503ec6a724... (k22, payload-5's words), novita.pkg = novita13.pkg
    d668f8a04e0f... (4541 files: dylib out14 77c6a48a6d6c..., front end of run 51986182070, 4539 shaders; private), correzioni.txt e9495221f738... (unchanged). Way back: payload-ios27-5.bin with the same package (k20 does not know the new requests
    and the driver goes back to one by one), then payload-ios27-4.bin. Asked for: Photos, Wi-Fi, animations, ios27-log.tar.
    Lines to read: "GPU time by function", "slow pass", "message 3 came after message 2 sent", "EAPOL of", "chains ended" with 0x5a/0x5b (should be none), "submits" in backboardd's frame timing, "native-metal: limits:".
- 26/12 19:20 (UTC+1): **THE FIFTH START ON THE PHONE (payload-ios27-5 + novita12, k20) AND THE CAUSES FOUND IN ITS LOGS** (ios27-log 3.tar, sensori.txt; private copy /tmp/f27e)
  - Luca (16:29): not hot; "lagga ancora", some things glitch, Photos ends, Wi-Fi lists the networks but calls the right password wrong.
  - **There IS a light sensor** (corrects the table at the top of this file): Android's sensor list names ltr569_l (light, REAR_ALS) and ltr569_p (proximity), a Lite-On LTR569, and kx021_acc. Automatic brightness can be made.
  - **The glitches: every one of the 122 GPU faults of that hour has one cause, and it is ours** (observed: 122 chains ended with 0x5a/0x5b and no MMU fault, all with RenderBox's uber_fragment, all with a fault pointer of pass start + 0x6c0).
    That function (iOS 27's glass, lock screen clock, widgets, wallpapers) declares 4 textures and 8 samplers, some of them its own constant ones. Mesa's pan_compiler.c says sampler_count = texture_count, which is GL's way of pairing them, so the
    draw's sampler table had 4 records; the shader asked for the 7th: 0x600 + 6 * 0x20 = 0x6c0, the 16 zero bytes behind the table. The pass was not drawn, and the GPU was reset each time (so part of the stutter goes with it).
    Cure in air.c: the count is one past the highest sampler the function declares or an argument buffer holds, also for entries read from the cache, so the cache's keys stay. Test shader mm_samp3_fs (3 samplers, 1 texture). Of 860 functions
    compiled again from the phone's journals only the six variants of uber_fragment change, and only in that count.
    A wrong hypothesis on the way, kept here so that nobody takes it again: the 612 bytes of scratch of that function. filter_blur uses 180 and never faulted. A pass that splits the scratch by variable was written and shelved (no clear gain).
    Guess, not proven: Mapple's faults of November on iOS 16 (fault pointers inside the descriptors) are the same thing.
  - **Photos ends** in Tungsten's PXCreateContext: NSAssert(width >= 1 && height >= 1). Tungsten does not ask the device, it reads _MTLDevice's structure of limits directly (offsets 132 and 136), which our device had left at zero. The front end
    fills 30 of its fields now (scion-front.patch, 6fd37d2, run 51986182070), each only if the base class has the field where 24A446 has it. newFunctionWithName: says why when it returns nil.
  - **Wi-Fi**: authentication and association are good (an association number comes back); the access point sends message 1 of WPA2's handshake four times, a second apart, and then lets us go with reason 15 (handshake timeout): our message 2 does
    not reach it. The arithmetic is right (checked on the host against the captured message 1's form). What differs from this phone's own driver (MotorolaMobilityLLC gen4m, branch android-15-release-vvta35, 4d9c628): it sends EAPOL as a data
    frame on TX ring 0, queue AC1, lowest fixed rate, no BA, with a PID and the TX status asked of the MCU; its broadcast WTBL entry is not the access point's; it sets the DMA scheduler up. All of that is in 626204d, kernel k21 = run 51982109295:
    `connsys_eapol=0..3` begins with one of four ways (it goes on to the next by itself), `connsys_shdl=0` leaves the scheduler alone. Only the phone can say whether it is enough.
  - Driver, more (scion-v7.patch): arrays of 1D textures (WeatherPoster's), variables in constant address space with an initialiser, a texture chosen at run time, functions that return a pointer, pointers that went through numbers, handles taken
    as 64-bit numbers from argument buffers, up to four threadgroup arguments, a constant number below 4096 as a null pointer. Host: "all 21530 checks passed". 946 of the phone's journal's functions come out the same byte for byte.
  - Refused still in that hour, by name: PridePoster's lightsMeshFragment (a pointer that changes round a loop) and updateParticles (a memcpy of 14 bytes), one linear IOSurface image of the TV widget, imageblocks (mtl27test's own), "foreign
    function" for WeatherPoster and AegirPoster (newFunctionWithName: had returned nil without a word).
- 26/12 15:45 (UTC+1): **THE DRIVER AFTER THE HAND-OVER: ARGUMENT BUFFERS, CUBES WRITTEN BY KERNELS, STORED MULTISAMPLED TEXTURES** (scion-v7.patch; not on the phone yet: the package after payload-ios27-5)
  - Argument buffers: the group is ordinary memory (UBO/SSBO) of 8-byte words, as ArgumentWords.h writes them. Its constants are loaded, its buffers' addresses used as global memory; textures and samplers get bindings, and at the draw or
    dispatch the runtime reads their words from the bound buffer, looks them up in a table of the live objects (support/live.c) and binds them; a word that names nothing gets the null texture (a writable one where the function writes). The map
    from word to binding is kept in the cache's entry (mm_arg_ext). 246 of the 467 functions of Apple's libraries that were refused for it now translate. Risks known: the words are read when the draw is encoded, not at the commit; a wrong kind
    of texture is not checked.
  - Kernels write cubes (as the 2D array of the faces) and 1D textures (one row): VFX's kernels 313 -> 328 of 353, ImageIO 17 of 27, Vista 33 of 56. The record of a written array counted its slices twice: corrected.
  - Safari's WebGL (WebKit.GPU) was refused "a multisampled depth or stencil attachment that is loaded or stored" and "texture 0 is a multisampled texture": depth and stencil of 4 samples are stored and loaded, a function reads the samples of a
    texture with memory (texture2d_ms), StoreAndMultisampleResolve = the pass stores and a second pass without draws averages.
  - Mip levels: a kernel writes and reads a level it computes (VFX's bloom and reprojection map): up to two written textures have their levels as attribute images of their own (MM_LEVEL_IMAGE); a level the texture lacks reaches one texel of
    the pass's own memory. VFX's kernels: 331 of 353.
  - **Our mistake found on the way:** nir_shader_info.num_images counts variables and is 0 for an AIR kernel after nir_shader_gather_info, so mm_lower_srgb_images never ran: a kernel that writes an sRGB texture stored linear values (too dark),
    one that reads it read encoded ones. images_used is asked now. Such kernels have entries of their own name in the shader cache (the old ones stay for an old driver): 94 of the ready-made ones have to go with the next package.
  - Still refused, by name: kernels with [[stage_in]], SIMD groups, the size of a texture chosen at run time, pointers in locals, depth resolves, layered rendering, tile shaders.
  - Host: "all 21409 checks passed"; 14971 of 14972 ready-made shaders come out the same byte for byte (the other one is an older entry), so the driver keeps out5's UUID. QEMU X4, X5 (k20, `sweetmali=4`): lock screen, gallery scrolled 28 times,
    Settings: nothing refused but the camera's imageblock shaders.
- 26/12 15:40 (UTC+1): **LUCA'S LINK: THE GSI OF oosexgang** (t.me/oosexgangcomm/14503; github.com/oosexgang/hakios-xnu-kernel, branch gsi, doc/gsi/*.md read; the image on Google Drive not downloaded)
  - iOS 27.2 with XNU built as a Linux program on the Linux Android already runs; Wi-Fi, sound, haptics, sensors, Bluetooth through Android's HALs by small daemons. Their own figures: a Galaxy M21 (Mali-G72) pages the home screen at about 19
    frames a second, a Snapdragon 778G at 51-53; a submission to the Mali through kbase 1.4-1.6 ms. No Metal for a Bifrost Mali in it (OpenGL ES for CoreAnimation alone), but its kernel publishes `DarwinMali` with panfrost's requests, which is what
    mali-metal speaks. The image of that tree "has not been booted yet".
  - Of use to us: iOS's side of sound (/dev/darwin-audio, 48 kHz 16-bit stereo), haptics (/dev/darwin-haptic, AHSFirmwareReadyNotifier), sensors and automatic brightness (darwin_motion_input, hw.backlight.*).
  - Luca (15:43, then 15:47): we stay on our own way, and their image is not tried, not even once; what is inside is read without starting it. Its code is public, so the image was not downloaded. Read: branch gsi (68f64d9) and branch
    `darwin` (f52ccab, 23/12: the whole kernel tree, drivers/ and Documentation/). Of use, by the table's order: components/wallpaper (CollectionsPoster's stripes drawn once: 6.8 of 12.3 ms of GPU there), Documentation/thermal.md +
    drivers/power/thermal.c, components/brightness, components/audio/audio_plugin.c, drivers/iokit/BoardHaptics.cpp, drivers/sensors/ssc.c, darwin/userland/inject_bluetool.c, components/camera, components/location,
    darwin/userland/inject_weather.c (Weather cannot read back the state it saves: Apple's error in 24B119, to be looked for in 24A446). Not to be used: components/apple-id (it pretends an activated iPhone to Apple).
- 26/12 14:10 (UTC+1): **THE FOURTH START ON THE PHONE (payload-ios27-4 + novita11, start 13:11) AND WHAT CAME OUT OF ITS LOGS** (ios27-log 2.tar; private copy /tmp/f27d)
  - Luca (13:17): it starts; "le animazioni scattano a volte vedo fluido ma va a rilento"; Wi-Fi goes on but finds no network; the power key switches the screen off and on, but the old picture shows for an instant at switching on; the battery's
    percentage is there; the wallpaper gallery went back to the lock screen by itself.
  - **Stutter, first cause: the GPU's queue in the kernel was one row for all programs.** The moving wallpaper (MercuryPosterExtension: one pass 750x1670, 4 samples, 562 KB of indices, 12-13.5 ms, 60 times a second at waking, unlocking and
    gestures) stood before backboardd's own frame (6-8 ms + 1.3 ms of scaling). **0234** (sweet_mali.c, sweet_mali_queue.h, SweetMali.cpp + the driver): three turns, the window server first; a chain names the IOSurfaces it reads and writes (IDs
    after the handles, bit 16 and bits 8-15 of SUBMIT's requirements), so that a surface is still drawn before it is shown; a chain that names none is a barrier. `sweetmaliturns=0` off, `sweetmaliquiet=US` (400), `sweetmalistarve=MS` (100).
    Tried on the host only: 4000 refreshes, frames ready in time 1703 -> 2998 with the wallpaper of 12.5 ms and 2206 -> 3878 with one of 3.3 ms, 95th percentile 144.7 -> 24.5 ms and 137.9 -> 16.1 ms; 7 x 20000 random chains, no chain out of order.
  - **Second cause: the wallpaper's pixels.** tools/ios27/posterscale: -[UIScreen nativeScale] times 0.60 in MercuryPosterExtension alone (its CAMetalLayer takes its size from there and is stretched): 450x1002, about a third of the work.
    `posterscale=PERCENT` (100: off). Not tried on the phone yet; how it looks cannot be seen in QEMU (the CPU does not draw Metal's layers).
  - Wi-Fi: Android leaves CONNSYS powered and asleep, and the radio did not answer. lamu_connsys.c now takes the power away and gives it back, in the order of Android's clk-mt6768-pg.c (LineageOS/android_kernel_motorola_lamu-modules,
    lineage-23.2, lines 1074-1220); `connsys_cycle=0` off. The radio cannot be tried on a computer.
  - Old picture at switching on: the light went on with "display on", the first new swap came 150-700 ms later. lamu_panel.c holds the light until the first new swap, 1 s at most ("SWEET PANEL: the first new picture N ms after the display on").
  - **PosterBoard ended (signal 5) while the gallery was scrolled**: CFRetain(NULL) in CoreImage's post_process, the output's -metalTexture is nil. `_CIMetalTextureCreateFromPaddedIOSurface` refuses a surface whose rows are not a multiple of the
    device's iosurfaceTextureAlignmentBytes; we say 64, which is what v7 needs (Mesa, pan_linear_or_tiled_row_align_req), and CreateCachedSurface rounds to 32 at least. Read in the code, not reproduced. Six words in the cache: at least 64
    (cache-words-lamu.txt, correzioni.txt).
  - **WeatherPoster ended at every start, 50 times**: VFX asks for -newArgumentEncoderWithArguments:, Metal's own form ends in a method that no class here had. ArgumentWords.h (scion-front.patch): MTLArgumentEncoder over 8-byte words (addresses,
    resource IDs, constants), from descriptors or from the AIR; reflection of argument buffers' members, plain ones too (148 of VFX's functions had none, now only its library functions; 179 of Apple's libraries read: 1024 -> 871 refused).
    The driver does not fill such bindings yet and refuses those functions by name: 0 of the 33144 recorded pipelines have one. So the Weather wallpaper may lack its clouds: real argument buffers are the next work on Metal.
  - Driver out7 (scion-v7.patch): the surfaces' names for 0234 + that refusal; all 21327 host checks pass. Its compiler is out5's, so it keeps out5's UUID (tools/ios27/metal/keep-uuid.py) and with it the 15 thousand ready-made shaders; 3647 more
    (2686 + 961) from crossing all journals, the phone's own included (12 of those took 110-190 ms in backboardd).
  - Runs: xnu27 51948907097 failed (one call with the old argument), 51949654543 hung for 20 minutes in the cache's restore (cancelled), 51951898860 = the same source again, good (k20, commit 480f128); metal27 51951867955, good.
  - Tried in QEMU: X2 (k19 + novita12, `sweetmali=4`): "package 1798290666: 3650 files, 0 problems", lock screen, the gallery opened and scrolled, "POSTERSCALE: ... drawn at 1.200 pixels a point instead of 2.000", PosterBoard did not end.
    X3 (k20, payload-ios27-5's boot-args): the same; a small program asked the new argument encoder for lengths, alignments and words: "ARGT: done, 0 BAD" (three of VFX's functions cannot be made without constants and were
    not checked). The light: in the overloaded guest the first new swap came after the 1 s limit ("lit all the same", 3 times); with the limit at 4 s, changed in the guest's memory: "the first new picture 1752 ms after the display on: the light
    with it". WeatherPoster started and did not abort, but it did not in X1 with the old front end either: the abort is not reproduced there. Posters ended only by runningboardd's time limit (0x8badf00d: the emulation is slow).
  - Not to be tried on a computer: the radio, 0234 in the kernel (`sweetmali=4` does not go through that queue).
  - **State: HANDED OVER 26/12 14:31 (UTC+1)**, put straight on Luca's PC (Downloads/ios27/giro5) and checked there: payload-ios27-5.bin be605c33060c... (k20; payload-4's words + posterscale in `sweetinject`; line 586 characters), novita.pkg = novita12.pkg
    7067d44d559b... (26 MB, private), correzioni.txt e9495221f738.... Way back: payload-ios27-4.bin, still on the phone (k19 ignores the driver's new bits). Asked for: ios27-log.tar and `dumpsys sensorservice` (is there a light sensor?).
    Lines to read in the log: "whose they were (0234)", "a client opened the GPU", "SWEET PANEL: the first new picture", "connsys:", "POSTERSCALE:", "SWEET DROP", "not supported: function".
- 26/12 09:10 (UTC+1): **LAST TOUR WITH THE FILES OF THE HAND-OVER; the gallery of wallpapers; Astronomy** (QEMU V2, V3: k19, novita10.pkg, payload-ios27-4's boot-args, `sweetmali=4`)
  - V2: "package 1798264592: 15254 files, 0 problems"; home, App Library, widgets, search, notifications, Control Center, a menu, edit, Settings, switcher: nothing of the interface ended. Shaders missing from the package: 2.
  - V2, once: the second Power press, 6 s after the first and with the guest overloaded, did not light the display (our own line "a Power press 3 s ago and iOS has not lit the display: lit all the same" came, the lock screen did not);
    a third press did. With 15 s between them every time right. Not seen on the phone, not looked into.
  - The gallery's previews ARE made: 12 `Snapshot.pks/Resources/*.atx` (ASTC 4x4, 375x835) under /private/var/mobile/Library/Application Support/PRBPosterExtensionDataStore, 7 of Kaleidoscope, also Photos, Gradient, Mercury.
    PosterBoard makes one at a time per provider and gives each 30 s (PBFPosterSnapshotThrottlePolicy); in QEMU 14 ran out of time ("Error during snapshotting"). Read with breakpoints on -[PFTFuture finishWithError:] (V3):
    only `_PUIPosterSnapshotSQLiteCacheAsyncImplementation` code -1, the cache that has no such picture yet. So slowness, as far as a computer can say; the phone has to say the rest.
  - **Astronomy (AegirPoster) aborts for want of its own files**: stage.py leaves only Info.plist of NanoUniverse.framework, and `-[NUNICalliopeResourceManager _generatePipeline...]` gets nil from newDefaultLibraryWithBundle.
    382 files, 126 MB (93 MB with gzip). MauiAUSP (a voice) fails for the same reason (TextToSpeechMauiSupport, 123 MB). Apple's disk can be read again without downloading it whole: fromapple's `disk()` behind a
    FUSE file (go-fuse, 60 lines), then apfs-fuse over it; only the pieces asked for are fetched.
    V4, with them put back (package 1798272006, "382 files, 0 problems"): AegirPoster no longer aborts; it opens its maps (ASTC, 1024x1024 with 11 levels) and its 6 pipelines (calliope_starfield, star, earth_surface,
    sprite_sun, earth_homosphere, atmosphere) are all built, 0.1 to 0.2 s each in QEMU; then the 30 s of a preview run out, as for the others. Not seen drawn yet (sweetmali=4 draws nothing).
    Its 13 shaders are in the package; made by the host's compiler too: 11 the same byte by byte, 1 not (2252 bytes against the guest's 2284, not looked into; the guest's was taken).
  - Compared Apple's whole disk with the volume: nothing else is missing but what stage.py leaves out on purpose (CarPlay, Diagnostics, RAW camera files, Watch faces, other languages, a voice, pictures of headphones).
  - **THE PACKAGE TO HAND OVER is now novita11.pkg**: package 1798272774, 15648 files, 179162862 bytes, sha256 f143c4473c71... = novita10 + NanoUniverse + its 13 shaders. V5: "15649 files, 0 problems"; Astronomy's pipelines now 13 to 18 ms each (the first two 0.1 s, pages read in), no abort in the 90 s it was watched. Private, as before.
    **State: HANDED OVER 26/12 10:05 (UTC+1) in the thread** at Luca's word (PC off): five encrypted parts and prepara.sh (joins, opens, checks every file's sha256; tried with dash: a part missing, a wrong key, the right one).
    In it: payload-ios27-4/-4b/-4c.bin, novita.pkg (= novita11), vecchio.pkg, correzioni.txt, ios27.sh, iosfile. Not started on the phone yet.
- 26/12 08:05 (UTC+1): **EVERY HEIC MADE OF TILES WAS BLACK** (so every photograph an iPhone took, and the wallpapers' previews of 750x1670): solved in QEMU with a boot-arg, `sweetsurfbook=15`
  - Seen: H3, 1440x2960 (18 tiles) written and read back at 5 dB; H4 (tools: a small program that writes and reads back 1024x1024 and 750x1670): every tile black, "CMPhotoScaleAndRotateSession signalled err=-16990" at
    lines 2479 and 2483 (the tile's right or lower edge lies outside the destination's clean aperture), then "decodeImageImp failed - NULL _blockArray".
  - Read with QEMU's gdb stub at those two lines: for the first tile the canvas's clean aperture is 750x1670, for all others 512x512, although CMPhoto takes the tile's away again after each copy (CMPhotoRemovePixelBufferCLAP ->
    CVBufferRemoveAttachment -> IOSurfaceClientRemoveBulkAttachments -> trap 9 of IOSurfaceRoot). The kernel's stand-in answered "done" and did nothing: Scion-Project's xnu has the code (traps 8 and 9, use counts, extended pixels;
    `sweetsurfbook`, drivers/display/sweetsurf/hakios.sweetsurf_use.h and docs/ios27/PIXEL10.md, which names the same -16990), but on for the Pixel 10 only, "until they were tried" elsewhere. Ours had 8 (the release in two steps).
  - H5, same kernel k19 with `sweetsurfbook=15` (1 use counts, 2 attachments taken away, 4 extended pixels, 8 release): 1024x1024 "how far each tile is: 0.5 0.5 0.5 0.5" (of 255), 750x1670 "0.5 0.5 0.5 0.6 0.5 0.6 0.6 0.6", three times: pass.
  - The use counts matter beyond pictures: IOSurfaceIsInUse always said "no", so a pool (CoreVideo's, a swap chain's) could give out a buffer another process still read. A possible cause of flashes; not proven.
  - payload-ios27-4.bin made again with it: sha256 1b24804d3276... (-4b b6d7141818b6... and -4c b277b78cfb52... do not have it and did not change). novita.pkg = novita10.pkg d82cba96bf59..., vecchio.pkg 0675b915be8c..., correzioni.txt 957a5393b69c...
- 26/12 07:20 (UTC+1): **THE PACKAGE FOR THE SECOND ROUND ON THE PHONE** (k19 = run 51900735847, driver out5, frontend run 51900153530, programs run 51900462099)
  - QEMU V1 (k19, novita9, the payload's own boot-args): "package ...: 15233 files, 0 problems"; "isssd is (1)"; lock screen, home, widgets, Control Center, Settings, switcher, Photos, Maps, Safari: no program of iOS's
    ended but those that ended before too (chronod once at the start, the voices' extensions, widgets' watchdogs while the computer is overloaded, Preferences once, a time-out waiting for its process); the display goes off
    by itself from the home screen ("display off", "backlight 0 of 2047").
  - sbfps on iPhone12,1's files: 4380 of 4888 requests asked for 15 (15..120); raised to 60; the home screen that stands still stays at 98 swaps in 10 s. In the same part of the tour 2600 swaps against 2000.
  - 0231, 300 s after the start: throttled sleeps tier 1 305 = 62 s, tier 2 15 = 89 s (before 547 = 151 s and 48 = 421 s). Later in the run the guest is overloaded and the numbers say nothing (1781 = 3099 s at 20 min).
  - Shaders missing from the package on the same tour: 67 -> 21, all put in (12302 + 2943 = novita10.pkg).
  - **HEIC needs two words more**: with the software encoder alone the probe's own session works ("picture 1: 256x256", videocodecd) but ImageIO fails as before: "CMPhotoCompressionSessionAddImage: err =
    kCMBaseObjectError_UnsupportedOperation [-12782] (codec: 'hvc1')" (read with OS_ACTIVITY_DT_MODE=1 in the job's environment, which copies os_log to stderr). CMPhotoIsTileEncoderAvailable('hvc1') is a dispatch_once
    that writes 1: iOS takes a tile encoder for granted, opens a VTTileCompressionSession, and only Apple's hardware has one. "No" instead
    (mov w0, #0; ret at 0x1a699d9ec: correzioni.txt, cache-words-lamu.txt) and CMPhoto takes VTCompressionSession: H3, "HEIC 512x512: written, 3781 bytes", "read back as public.heic, PSNR R 48.2 G 50.7 B 47.1 dB: pass".
    `ios27.sh avvia` puts correzioni.txt's words in by itself, so the new correzioni.txt must go to the phone with the payload. Once in H3 videocodecd ended itself (SIGKILL by itself, 200 s after the start, the guest
    overloaded) and launchd started it again; not seen in H1 and H2, cause not looked for.
    scion-kernel's HEVC-ENCODE.md does not know this ("not yet run on a phone"). None of PosterBoard, chronod, videocodecd holds com.apple.videotoolbox.encode-in-process: videocodecd alone needs the library.
- 26/12 05:55 (UTC+1): **TWO MORE CAUSES OF STUTTERS, AND FOUR MENDINGS FROM THE S9 PORTS** (kernel run 51899005256 = k18, frontend run 51900153530; nothing on the phone yet)
  - **The kernel took the eMMC for a disk that turns** (0231). The boot logs say "isssd is (0)": bsd/dev/sweet_ufs.c did not answer DKIOCISSOLIDSTATE. A program of low
    priority then sleeps 40/85/200 ms at each turn of its reads (throttle tiers 1 to 3) instead of 5/15/25, and HFS+ looks for "hot files" to move together. Counted in QEMU, 300 s after the
    start (`thr.py`, reads sweet_throttle_sleeps): tier 1 547 sleeps, 151 s; tier 2 48 sleeps, 421 s. Source: Scion-Project/xnu 1d68d4d4 (#190); there, on a Galaxy S9, frames two refreshes
    apart went from 127 to 7 in ten swipes. Off: boot-arg `sweetssd=0`. New line on the console: "SWEET THROTTLE: ...".
  - **SpringBoard asks for 15 to 30 pictures a second** for much of its own motion (scion-kernel docs/ios27/PACING.md section 7; on their S9 flicks 43.8 -> 58.7 pictures a second once raised).
    tools/ios27/sbfps, put in by the kernel's own boot-arg `sweetinject=/usr/local/lib/sbfps.dylib,SpringBoard`; off: `sb_fps=0`. Costs 1 to 3 degrees there. Whether iPhone12,1's files ask so too:
    its line "SBFPS: ... of ... requests raised" says it.
    One thing theirs gets wrong for us: the Clock icon's second hand (SBHClockApplicationIconImageView, a display link of 10..120 preferring 10, there as long as the home screen is) would run at
    60, so the GPU would draw 60 pictures a second of a screen that stands still. Ours leaves alone whoever prefers less than 15.
  - 0232 (run 51900735847 = k19): a library named in `sweetinject=` that is not on the volume is left out instead of ending the program: the payload starts without its package too.
  - **No HEIC picture can be written on iOS 27**: VideoToolbox has an HEVC encoder only with Apple's hardware, and the wallpaper gallery's previews (PosterBoard) and the widgets' icons (chronod) are
    HEIC (scion-kernel docs/ios27/HEVC-ENCODE.md; CMPhoto -12782). Their software encoder (kvazaar, BSD-3) built by progs27 (tools/ios27/hevcenc, run 51900462099), put into videocodecd by
    `sweetinject=...;/usr/lib/hevcenc27.dylib,videocodecd hevcenc=1`. Never run on any phone; to be tried in QEMU with its probe.
  - Taken with it from Scion-Project/xnu after our commit: c3ee49e (mmu_kvtop_wpreflight reads PAR_EL1 after its isb), fb85434 (a copy through a window waits for the user's page), b1f2c49 +
    scion-kernel b79bc6e (an IOSurface let go in two steps: a memmove in backboardd's IOSurfaceClientGetBulkAttachments); from scion-kernel 3bfefa3 (**iOS 27 reads a Wi-Fi join's outcome from the event:
    ours was empty, so every join would have counted as failed and the network would not be remembered**), all found by danstronics/ios27-s9plus-exynos. xnu27/scion.patch holds what is not in the fork.
    Not needed here: 1f04614 (our clock is 13 MHz), 4fca602 (sweet_ufs.c has its two queues), 52ee2e0 (SweetMali keeps closed buffers since 0173).
  - Driver: the references of textures and heaps are counted atomically (scion-kernel 819cb34; a texture was freed under backboardd's render thread; the heaps are ours). Its other half, the watchdog
    that does not count a suspended process's time, we had. UUID 4C4C442455553144A13232DDB47DD5D5 (out5), all 21325 host checks pass; the shader cache is made again for it.
  - Frontend (scion-front.patch = 8639ed9): pipelines say what their functions bind (Weather's sky asks by name), "await commands.completed()" no longer an unknown selector.
  - Still missing in the ready-made cache when novita6 was tried: 67 shaders. A blind tour of all apps, Settings, switcher, Control Center and the wallpaper gallery (`warm9.sh`) collects them.
- 26/12 02:40 (UTC+1): **A GROUP THAT NEVER SLEEPS NEVER GOT ITS TURN** (0230, ef00b3e; run 51878438521)
  - k14 = run 51873894085 (3c210c1): compiled. In QEMU (P9): decmpfs type 16 registered, no "hfs_clonefile" any more, "SWEET PANEL: backlight ... nothing sent: a computer", the Power key takes the light to 0 and back each time; once the net
    under it was needed (a press not answered in 3 s: lit all the same).
  - Found with the Safari test, whose thread slept 200 s and then waited 180 s for a processor: in P8 and P9 (4 CPUs, 200-660 threads that want to run) threads at priority 31 waited 60-390 s while others of the same priority ran every second.
    Read out of the guest's memory (a dump of the clutch scheduler's groups): they all sit in groups with score 0, "used 0.0 ms, blocked 0.000 ms": the window server's (26-41 threads at default QoS, with cfprefsd's, logd's and xpcproxy's that
    work for it), SpringBoard's (67-131), chronod's, launchd's own.
  - The fault is in XNU's own rule (sched_clutch.c, "Thread group CPU starvation avoidance"): a group that waits is to win one point of score an interval, by ageing the time it used; but with no blocked time at all the used time goes to 0, and
    0 and 0 mean "leave the score as it is", which is 0. A group of which one thread or another always waits never has blocked time (what it had is divided by ten every 500 ms, down to 0). On an iPhone the processors are idle often enough.
  - 0230 (LAMU only, `sweetturns=0`: the old way): a group that waited an interval counts as blocked for 1 ms at least; an interval is the others' quanta divided by the number of processors; each waiting thread counts, up to 8. Not proven yet here.
  - Whether the phone has it: likely in the first minutes after a start and when an app opens (it has no "SWEET TOP" line in the logs so far, k9 is too old); it would fit "Comparsa da sola", the late widgets and the programs that gave up on
    the window server after 5 s.
- 25/12 11:40 (UTC+1): `fromapple follow` goes on with a file that was broken off (go test: broken off half-way, damaged, all there); tools/ios27/ios27.sh = the phone's steps (tried with stand-ins only).
- `panfrost_overdraw_alpha()` looked wrong (its parameters, `!info.enabled`; the same in Mesa 26.3.2): it only decides forward
  pixel kill for opaque draws. No visible defect, no gain: closed.
- 11:15: **CPU time of a frame** (round 80, 1980 samples of the two threads that make it): QuartzCore half; ours 44 %, of which
  the shim's kernel calls 11 % and its per-SUBMIT log line, flushed each time, 6 %. In a busy 10 s (~270 frames): 6404 SUBMITs
  106 ms, 6970 WAIT_BOs 113 ms, fix44 answering none of them on Mesa 25. **0212 + air53**: the kernel says in its replies which
  chains are over, the shim answers WAIT_BO by itself and writes its log 64 KB at a time. Expected: ~0.8 of ~5.5 ms a frame; the
  phone has to say. Next, with names on the samples (tools/air/names.py): state 16 us and draw_vbo 16 us a draw.
- The shim and sweetsbar compile for iOS here on Linux with clang-18 and the Darwin headers of the ziglang package (PyPI): a
  check before a Mac is free.
- 11:20: GitHub has had no Mac free since 9:20 (queued jobs are dropped after ~15 minutes). `sweetsbar.dylib` no longer needs
  one: `tools/sweetsbar/linux/build.sh`, clang + ld64.lld 18, the headers above, CoreFoundation's few calls declared by hand,
  the linker's stubs written from the object's own undefined symbols. arm64, minos 16.0, chained fixups, ad-hoc signature,
  linked to CoreFoundation, libobjc and libSystem. sbar.yml runs on ubuntu-24.04 by default: run 51307545731 gives byte for byte
  the library built here (64e8b6d3...). Not booted yet.
