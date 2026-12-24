# air: HakiOS-MTK's Metal driver on our kernel (rounds air1-air4, 2026-12-05)

metal2 (NativeMetal frontend -> metal2vulkan -> PanVK) tops out near 26-30 fps here: its cost is the CPU of the display
thread, ~0.2 ms a draw and ~0.8 ms a pass, flat across the whole stack (metal16-19 profiles). HakiOS-MTK
(github.com/oosexgang/xnu-kernel-mtk-helio, MIT, the base of the other MT6768 port) drives the same Mali-G52 with a much
shorter road: Metal's AIR bitcode -> NIR by its own reader (no LLVM) -> Gallium panfrost, one Objective-C/C++ driver over a
small C contract (`rwa_*`). air puts that driver on our kernel, beside metal2, process by process.

## Pieces

| On the phone | Built from | What |
|---|---|---|
| `/usr/local/lib/libsweet-air.dylib` | Mesa 25.0.7 + `tools/mesa-ios/patch-mesa.py` + `patch-air.py mesa` | libOSMesa with their AIR frontend and `air_metal.c` (the `rwa_*` contract); Gallium panfrost on our SweetMali shim, the same as the OpenGL library |
| `/usr/local/lib/libsweet-air-metal.dylib` | their `userland/src/hakiosmetal.m` + `src/metal/*.cpp` + `patch-air.py plugin` | the Metal driver (HakiosMetalDevice and the rest) |
| `/var/sweet/air.allow` | air-ios.yml | processes that get it (one name a line); default `backboardd.orig` (air9), `mtltest-air`, `mtltest-airqc` |
| `/var/sweet/air.args` | (optional, by hand) | words added to their boot-argument switches: `rwm_finish=1`, `air_inplace=0`, ... |
| `/var/tmp/sweetair.log` | | everything the driver and the library say (their `kern.hakios.say`), "[process pid] text" |
| `/var/sweet/air-quarantine` | `tools/air/air-quarantine.txt` | render pipelines whose draws are kept but not rasterized (air4) |
| `/var/tmp/sweetair-quarantine.txt`, `sweetair-known.txt` | the driver | pipelines it quarantined itself / saw finish in time (air4) |
| `/var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt`, `sweetair-nir-...` | SweetMTLDriver, the driver | snapshots; a quarantined pipeline's NIR |

SweetMTLDriver (tools/metal2) chooses: a process named in `air.allow`, or backboardd in an abtest phase with the token
`air`, gets `[[HakiosMetalDevice alloc] initWithAcceleratorPort:]` from `libsweet-air-metal.dylib`; every other process
(and any process where that fails) gets metal2 as before. Its log line: `air1: device ... (HakiosMetalDevice) ...` in
sweetmtl2.log.

## What patch-air.py changes in their code

- **Screen**: `air_metal.c` opens panfrost with `sweet_panfrost_screen()` (our winsys), not `drmOpenWithType` +
  `panfrost_drm_screen_create`.
- **IOSurfaces in place**: their kernel described a surface and gave its memory to the GPU by its ID (HakiosGPU,
  kHakiosSurface). Here `drawable.cpp` describes it with IOSurface's own calls and `rwa_texture_from_surface` imports its
  pages through the shim (`sweet_drm_import_host`, as libOSMesa does), cleaning and invalidating them once
  (`sweet_air_mesa.c`). `air_inplace=0` sends every surface down their copy roads instead.
- **Caches**: the Mali does not snoop the CPU's caches and our kernel does not keep surfaces coherent as theirs did, so at
  -commit the surfaces a command buffer reads or draws in place are cleaned and invalidated
  (`sweet_air_clean_commit` in `sweet_air_worker.cpp`, called from rwm_command_commit), by metal2's rules since air3:
  the display's own surfaces are left to the kernel, the rest shared among the cores. `air_noclean=1` turns it off,
  `air_cleanall=1` (token `aircleanall`) cleans every surface on the committing thread as air1/air2 did.
- **The big stack** (air3): their `rwm_on_big_stack` made and joined a 16 MB thread for every call; ours
  (`sweet_air_worker.cpp`) keeps one for each calling thread, the display thread's bound to its Cortex-A75. Theirs stays
  as `rwm_on_big_stack_percall` (`air_percall=1`, token `aircall`).
- **Logs and switches**: `sweet_air_glue.h` (forced include) sends their `sysctlbyname("kern.hakios.*")` to
  `sweet_air_say.c`; `kern.bootargs` reads the real ones plus `/var/sweet/air.args`. `rwm_print` (their log.cpp) is
  `sweet_air_log.c`.
- **Paths**: `/hakios/lib/libhakiosair.dylib` -> `/usr/local/lib/libsweet-air.dylib`, `/hakios/share/` ->
  `/usr/local/share/sweet/air/`.
- **Function constants** (what QuartzCore specializes): their `inject.c` hooks (camtl=1) copied verbatim into
  `sweet_air_specialize.c`; SweetMTLDriver calls `sweet_air_specialize()` before making the device
  (`/var/sweet/air-nospecialize` leaves them out).
- **Mesa**: their `air-frontend.patch` (the frontend's meson line) and `panfrost-hakios-perf.patch` without its pan_job.c
  hunk (every UBO pushed, 16-bit UBO loads widened, small private arrays in registers, no transaction elimination);
  their job-queue calls (`hakios_drm_*_seq`) stay absent, so command buffers wait on fences (their synchronous mode).

Not taken: their kernel (we keep ours), their panfrost-darwin.patch (ours is patch-mesa.py), their macOS QuartzCore
metallib (our iOS image has QuartzCore's own default.metallib; mtltest-airqc measures how much of it translates).

## Tests

`mtltest` is one program under three names (air-ios.yml): `mtltest` (metal2), `mtltest-air` (air), `mtltest-airqc` (air,
QuartzCore's shaders only). Lines in /var/tmp/sweetmtltest.log start with the name. `bench draws` / `bench passes` give
the CPU a draw and a pass cost on each driver.

## air2 (after fetch air_fetch1)

air1 put backboardd on air for one abtest phase: CoreAnimation ran on it, the display thread used ~5 ms of CPU a frame
(metal2: ~27 ms), backboardd ~46 % of a CPU (metal2: ~64 %), and the presenter showed **151-165 frames per 10 s against
103-113** for metal2 in the same touch replay. One window server died: QuartzCore's fixed_frag_lph_cph stores to
[[depth]] in a pipeline without a depth attachment and their library refused it ("Metal failed to build render
pipeline"). air2:

- **depth stores dropped** instead of the refusal (`patch-air.py`, the output variable retired too);
- **commits not waited for**: `rwa_flush_seq`/`rwa_wait_seq` made of Gallium fences (a ring of 64), so their
  `rwm_submit` no longer finishes the GPU at every commit (air1: ~10 ms a frame waiting); completed handlers and
  -waitUntilCompleted wait for the fence. `air_sync=1` in air.args or the abtest token `airsync`: the air1 way;
- **GPU-scaled panel frames** for air (SweetMTLDriver, `airhook`): HakiosMetalCommandBuffer's
  -renderCommandEncoderWithDescriptor: and -commit swizzled in air processes; a frame of the presented size gets the
  shadow pass of metal10 and `{frame, shadow}` goes to the kernel (air1's presenter scaled on the CPU, 15 ms a frame);
- **snapshots**: `/var/tmp/sweetshot-air-<pid>-<n>.txt`, every 20 s, 8 a process, one pixel in 4 (BGRA, zlib, base64);
- **pace line** `air2: pace: ...; moving N fps`, the same measure as metal2's metal13 line;
- **pipeline warm-up**: `rwm-recipes.txt` (83 of the window server's pipelines, rebuilt from air1's `rwr` lines; 202 since air30, 204 since air31, 206 since air33) and
  their warm-up reading QuartzCore's own `default.metallib`;
- mtltest-air / mtltest-airqc start a background copy that waits for sweetaccel-d (air1 ran them before Metal was up).

## air3 (after fetch air_fetch2)

air2 on backboardd (abtest phase "air"): **moving 42.8-46.0 fps against metal2's 26-29**, the presenter 199-270 frames
per 10 s (all GPU-scaled, GPU wait 0.7-7 ms) against 107-125, no crash (the depth stores of fixed_frag_lph_cph dropped
as planned), correct pictures in the 11 snapshots. Their perf line: ~75-80 draws a command buffer, the work run at
commit **12.2 ms/cb** (per draw: state ~42 us, draw_vbo ~105 us), GPU wait 0.5 ms/cb (the fences work). PRF: that work
ran on fresh threads on the Cortex-A55s (CPUs 0-5 held ~70 % of backboardd's samples; metal2's ~62 % are on CPU 6),
kernel time 41 % of backboardd's. mtltest-air, drawing beside the air backboardd, made the GPU reset 39 times (chains
on slot 0 not ended in 2 s) for as long as it ran, which spoiled the airsync phase. air3:

- **kept big-stack threads** (`sweet_air_worker.cpp`): one 16 MB thread a calling thread, kept, each call inside an
  autorelease pool; the display thread's (`sweet-air-display`) binds itself to the display thread's core by kernel
  0170 (it names itself `com.apple.coreanimation.display.primary` for a moment), user-interactive QoS. Tokens:
  `aircall` (a thread a call, air2), `airnobind` (kept, not bound);
- **commit-time cleaning by metal2's rules**: the frame (828x1792, drawn and then sampled for its shadow) and the
  panel-sized shadow (720x1604) are left to the kernel where `sweetmali.fbcaps` bit 0 says it cleans what it shows
  (each cleaned once, when first seen); every sampled surface counted (air2 stopped at 32); from 2 MB, 1 MB pieces by
  `dispatch_apply`. Token `aircleanall`: air2's way;
- a line every 10 s, `air3 10s: N commits; cleaned ... in X ms ...; the display's own left to the kernel ...; kept
  threads: N calls, X ms each, Y ms of it handing over`;
- SweetMTLDriver's profiler watches `sweet-air-display` too and CPU-samples it with the display thread ("metal18 cpu:
  display thread + sweet-air-display (air3)");
- drop-metal: the mtltest runs only with `air_tests` (`metal2` or `all`).

## air4 (after fetch air_fetch3)

The boot of air_fetch3 had the GPU at **299 MHz** (Android left its PLL low; the kernel's syspll_d3 fallback measured
299 too) instead of 796-823: every phase GPU-bound (a frame's fragment chain 25 ms instead of 9-10), metal2 8-18 fps,
air 21-30, so no fps comparison with air2. What it showed:

- air3 works as built: the display thread's kept thread bound to CPU 6 ("SWEET BIG" twice per air window server,
  sweet-air-display on CPU 6), handing over 0.1 ms; the commit's cleaning 0.05 ms (17-46 MB per 10 s; 0.8-1.4 GB of the
  display's own left to the kernel);
- **the kernel held 64 % of backboardd's samples**: air asked for mode 1, so every SUBMIT cleaned and every WAIT_BO that
  found its buffer idle invalidated all imported pages (FlushPoC_Dcache/clean_mmu_dcache from SweetMaliUserClient::waitBO
  and ::submit) -- and Mesa's buffer cache asks WAIT_BO for every buffer it looks at (panfrost_pool_init/alloc_backing ->
  panfrost_bo_create -> panfrost_bo_cache_fetch -> panfrost_kmod_bo_wait: half of the commit's samples);
- **a pipeline hangs the GPU**: com.apple.coreanimation.draw.PBGRABsovXm_TmuaA2Xhf_Ixrg_Isqr (fixed_vert_lph_spc /
  fixed_frag_lph_cph), built on demand after the touch replay starts; from its first draw a fragment chain "did not end
  in 2000 ms (status 0x8)", 42 resets in the aircall phase and 20 in the last, 0.3 frames a second, pictures half drawn
  (what the user saw as images overlapping). The same pipeline was built in air2's airsync phase, which hung the same way.

air4:

- **mode 3 on air** (SweetMTLDriver sets SWEET_MALI_SELF_COHERENT=1 before making the device, as for metal2; token
  `airkclean` or /var/sweet/mali-kernel-clean: the kernel's way): the commit's cleaning covers processor -> GPU; when the GPU
  is done with a buffer, its targets that are not the display's are invalidated (`sweet_air_completed`), and a texture
  over a surface is invalidated before -getBytes: reads it;
- **pipeline guard** (`sweet_air_worker.cpp`): draws of a quarantined pipeline (/var/sweet/air-quarantine, shipped with
  the one above; /var/tmp/sweetair-quarantine.txt, learned) are kept with an empty scissor (loads and clears happen, no
  fragment work); a command buffer with a pipeline never seen finish in time is waited for after it is sent, up to 1.5 s,
  and its new pipelines are quarantined when it is not done (known ones: /var/tmp/sweetair-known.txt); a quarantined
  pipeline's NIR, as panfrost gets it, goes to /var/tmp/sweetair-nir-<boot>-<pid>-<n>.txt (`sweet_air_dump_next` in the
  library); a buffer over 1.5 s from -commit to done is named with its pipelines. Token `airnoguard`: none of it;
- a line every 10 s, `air4 10s: imported pages kept coherent by ...; after the GPU N surfaces (M MB) invalidated; guard:
  N buffers with new pipelines waited for (X ms), N pipelines quarantined, N draws not rasterized, N buffers over 1.5 s`;
- snapshots renamed `/var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt` (early in sweet-boot's 32 MB outbox, which was full
  before air_fetch3's later snapshots) and those of earlier boots removed (by kern.bootsessionuuid).

## air5 (after air_fetch4) and air6 (after air_fetch5)

air4's first air window server: **moving 52-54 fps**, 0 resets; the user: "perfect, fluid". The later ones hung on
buffers holding the "Isqr" pipelines, so air5 quarantined the family (`*_Isqr` in air-quarantine.txt: a "*TEXT" line
takes every label containing TEXT) and wrote the shader dump as "<indent>|text". air_fetch5: the first air window
server again 52-56 fps, 0 resets; the second, with every Isqr draw unrasterized, still hung (46 resets), its slow
buffers drawing only pipelines the first had drawn at 55 fps. Four boots out of four: the first air window server of a
boot is clean, every later one hangs soon after the touch replay starts (air2's airsync phase included).

air6 is a test round: abtest `60 base;150 air;90 base;0 air;replay 45 10` (an air window server after a metal2 one,
not after an air one: does it hang?), and the hang traced to its pass: panfrost tags every batch it sends in the
shim's chain log (`jc <address> fragment air b<seq> WxH f<format> d<draws>`, pan_job.c, patch-air.py), and when a
command buffer takes over 1.5 s the driver writes its passes (target size, Metal pixel format, draws, pipelines) and the
log's last 256 KB to `/var/tmp/sweetair-hang-<boot>-<pid>-<n>.txt` (3 a process; the kernel's "chain 0x... did not end"
is one of those jc lines). The chain log is truncated past 4 MB.

## air7 (after air_fetch6)

air_fetch6 (abtest `60 base;150 air;90 base;0 air;replay 45 10`): the first air window server of the boot hung too
(from 14 s in, then one buffer in two seconds for the whole phase), and the one after metal2 ran clean for seven
minutes, then hung once a minute (the status bar clock) after AegirPoster and PridePosterExtension opened the GPU: not
a carry-over from an earlier air process. The chain tags matched 10 hung chains: all fragment chains of 828x1792
passes, all in batches whose pool went past one 64 KB slab (about 95 of 9800 batches did; none of the 8970 others
hung). A pool goes past 64 KB when air_metal.c uploads a constant buffer the shader reads at a run-time offset: the
whole rest of the Metal buffer, 175-650 KB a draw, read out of write-combined memory.

air7: the GPU reads 64 KB of a uniform buffer at most (panfrost's descriptor), so such a buffer is bound in place at a
16-byte aligned offset (no copy) or 64 KB of it are uploaded (`SWEET_AIR_UBO_UPLOAD=1`: the whole upload, as before);
"air7 10s" lines count them. Chain tags add ` p<pool buffers>/<varying pool buffers>`. Kernel patch 0182 prints the
MMU's and both slots' state when a chain hangs (a page fault stalls the address space and shows as status 0x8 too).

## air8 (after air_fetch7)

air_fetch7 (payload-metal16 = kernel 0182, same abtest): the first air window server ran its whole phase, replay
included, without a reset (air6's hung from 14 s in); moving 51-54 fps; ~4500 constant buffers every 10 s bound in
place instead of copied. The last one ran clean through its replay and seven idle minutes, then hung 15 times from
+440 s (AegirPoster and PridePosterExtension had just opened the GPU). Kernel 0182 at every hang: an AS0 page fault,
translation fault at level 3 on an **instruction fetch**, at the first byte of a 64 KB address slot (0x215a70000,
0x215c10000 three times, 0x2189e0000 four times, ...), addresses much older than the hung batch's; slot 0 on the air
fragment chain's first job, slot 1 idle.

Code at the first byte of a buffer is where panfrost puts a draw's blend shader (a 4 KB executable buffer per draw).
On Bifrost a fragment shader's BLEND for colour target n reads the n-th blend descriptor after the renderer state,
and panfrost writes as many as the framebuffer has colour buffers; CoreAnimation's pipelines declare two attachments.
A shader writing a target the framebuffer lacks reads whatever the reused pool memory held: often an older draw's
"blend shader at X", X a buffer since closed. air8: eight blend descriptors always (those past the framebuffer off),
executable buffers never closed (`SWEET_AIR_EXEC_EVICT=1`: as before), "air8 10s" lines count the draws that write
past the framebuffer, and the hang file ends with the shim's buffer history (`sweet_drm_bo_history`: made/closed with
GPU addresses, on the kernel's clock).

## air9 (after air_fetch7_1, the air8 round): air is backboardd's driver

air_fetch7_1: **0 GPU resets in the whole boot** (both air phases, the replays, the poster processes starting at +428 s
of the last phase, ten minutes on). Moving 53-56 fps on air (metal2: 25-32). "air8 10s": about one draw in ten has a
fragment shader writing a colour target past the framebuffer's -- the stale blend descriptors air8 replaced. Snapshots:
home, lock screen and App Library drawn right.

air9: `air.allow` ships with `backboardd.orig`, so backboardd is on air at every boot (metal2 still if the air library
cannot be loaded); earlier boots' hang files are removed at a process's first 10 s line.

## air10 (after air_fetch8, the air9 round)

air_fetch8: air9's first boot with air as backboardd's driver: 0 resets; Settings, the widget page and the App Library
drawn right; moving 46-50 fps with apps open, yet 69% of frames on time, 25% a refresh late, 5% later still (the same
as air8's boot: the stutter). GPU addresses: 1.5 GB used up in 5 minutes (13 GB in 25 in air7's boot).

air10: (1) the Isqr pipelines draw again and the pipeline guard is off unless asked (`SWEET_AIR_GUARD` /
`air_guard=1`); (2) frames (buffers drawing into the display's surfaces) more than 20 ms apart are put down to the GPU,
our encoding, the late commit or the rest ("air10 10s" lines, up to 8 "air10: a frame ..." lines a 10 s with their
times on the kernel's clock); (3) kernel 0183: GPU addresses handed out again 30 s after their buffer was unmapped,
and the whole address space locked and flushed (FLUSH_MEM) before each update (payload-metal17; payload-metal17-noreuse
has sweetmalivareuse=0 sweetmaliflush=0).


## air11 (after air_fetch10, payload-metal17-noreuse)

air_fetch10: with the Isqr pipelines drawn the GPU hung 35 times, each an AS0 translation fault (level 2) on an
instruction fetch at 0x6970000. air11: the shipped quarantine applies without the guard, up to 4 quarantined
pipelines' NIR dumped, the two libraries' load addresses printed once ("air11: images").

## air12 (after air_fetch11, payload-metal18 + drop-air11)

air_fetch11: the Isqr pipelines quarantined (5329 draws not rasterized) and still **23 GPU hangs**, each an AS0
translation fault (level 2) on an instruction fetch at **0x185e0000**. The window server's buffer history (sweet-drm,
in the hang file) has a 4 KB *executable* buffer at **0x1185e0000**, made at 819.46 s; the first hung chain started at
819.49 s. Bifrost's BLEND descriptor holds only the low 32 bits of a blend shader's address and the GPU takes the upper
32 from the fragment shader's (Mesa, pan_cmdstream.c `panfrost_emit_blend`: "The blend shader's address needs to be at
the same top 32 bit as the fragment shader. TODO: Ensure that's always the case."). Linux's panfrost never meets the
case (its GPU address space ends at 4 GB); kbase keeps executable memory in a 4 GB EXEC_VA zone. Ours is one 32 GB
space for every process, never reused: past 4 GB (here at 813 s) a new blend shader and an older fragment shader
differ in the upper bits, and the GPU fetches code at the wrong address. That is why the first window server of a boot
looked clean (air2-air5) and later ones hung "by content" (draws with blend shaders), and why air11's quarantine did not
help.

air12: (1) kernel **0185**: buffers made without PANFROST_BO_NOEXEC get addresses from 0x700000000-0x800000000 (one
4 GB, the same upper 32 bits), none across a 16 MB boundary (Linux's panfrost: the program counter is 24 bits);
everything else below (payload-metal19); (2) patch-air.py: every draw's blend shaders are checked against the fragment
shader's upper 32 bits; where they differ (an older kernel) that target is turned off instead of hanging the GPU;
"air12 10s" lines count draws with blend shaders and those turned off, "air12: the first blend shader at 0x..."
says where they are (0x7........ with 0185); (3) `air-quarantine.txt` empty again (comments only): the Isqr draws are
back on screen.

## air13 (2026-12-12, after air_fetch15): diagnostics only

payload-metal21 (kernel 0187) draws right, but vector content is missing (the battery widgets' rings, most of Control
Center's glyphs) and text turns grainy while home zooms. `patch-air.py` (`air13_diagnostics`) adds bounded lines,
"air13:" first, to sweetair.log, with no change of behaviour: the first 32 depth/stencil states and samplers (with
their labels), the first 48 render passes with a depth or stencil texture (formats, sizes, load/store actions) and a
count every 512 passes, mipmap generation (the first 24, then every 64th), the first 48 textures made in A8/R8/RG8 or
a stencil format, and the first 48 IOSurface textures in R8/RG8 ('LA08', whose in-place import is refused) with the
road they took (0 in place, 2 copied in, ...; -1 none).

## air14 (2026-12-12, after air_fetch16): which pipelines draw, and a black switch

air13 put out the stencil (no pass has one), the LA08 surface (one, copied in) and the quarantine (empty): the
missing glyphs' draws run and come out wrong or transparent. `air14_census_and_black` in `patch-air.py`:
- a census every 10 s of a process that drew: "air14 census Ns: N binds: label=count ..." (the 48 most bound, labels
  without "com.apple.coreanimation.draw."), only for windows with a pipeline new to the process or one named in
  air_black, at most 150 a process;
- `/var/sweet/air.args` "air_black=SUB1,SUB2" (up to 8 substrings): pipelines whose label contains one are built with
  blending rgb Zero/Zero, alpha One/Zero -- their fragments come out opaque black. Said once a pipeline ("air14:
  black: LABEL (matches SUB)"). Glyphs that come out black make fragments (the colour is wrong); still nothing means the
  fragments are lost before. The substrings are changed by repacking the drop with another air.args, no build.

## air15 (2026-12-12): HakiOS-MTK's later fixes for the Mali-G52 r1, and a fetch test

`air15_mesa_fixes` in `patch-air.py`, in the mesa step, from HakiOS-MTK db32d08 (MIT; our pin is fa0e15f):
- `mesa-fixes/panfrost-v7-swz-h8.patch`: a halfword swizzle of an 8-bit instruction's source has no SWZ.v4i8
  encoding; without assertions the compiler wrote garbage into the instruction's other fields (wrong code, no fault).
- `mesa-fixes/panfrost-v7-b8csel.patch`: a b8csel of 16/32-bit values emitted as MUX.v4i8 + SWZ.v4i8, a reserved
  encoding (status 0x51); now a csel of the values' width.
- air_metal.c bind_stage: a default sampler in every slot the shader declares a sampler at (their 77b07a2): an empty
  slot is 32 zero bytes to panfrost.
- air_to_nir.c: `/var/sweet/air.args` "air_fetchtest=1" makes colour 0 of every fragment shader 0.5 x what the target
  holds (read through the framebuffer fetch) + half red: layers over layers grow redder where the read works, a flat
  0.5 red where it reads 0 (their rwa_tint=4).

## air16 (2026-12-12): the fetch test without hardware blending, and Mesa-side logs of the read

- `/var/sweet/air.args` "air_noblend=1" (plugin, `metal/recipes.cpp` rwm_xm_blend_apply, which the warm-up's recipes
  and the pipelines made at a draw both go through): every pipeline's colour attachments without hardware blending.
  With "air_fetchtest=1 air_noblend=1 rwm_xm_blend=0" the test is decisive: a flat 128 red everywhere = the read gives
  0; reds growing with the layers (128, 192, 224...) = the read works. The phone is not usable in that boot.
- `air16_mesa_logs` (mesa step), bounded lines into sweetair.log through `sweet_air_line`:
  - pan_cmdstream.c panfrost_upload_rt_conversion_sysval, first 32: "air16: rt conversion rt R size S: N cbuf(s),
    cbuf bound|NONE, format F (WxH) -> 0x..." (the descriptor LD_TILE converts with; NONE = no colour buffer there);
  - pan_shader.c after compile_shader, first 32 fragment shaders with a fetch: "air16: fragment shader with a fetch:
    reads targets, fbfetch, fpk, wait_6, wait_7, sysvals, registers, bytes";
  - pan_cmdstream.c panfrost_prepare_fs_state (v6/v7), first 24 draws whose shader reads its targets: forward pixel
    kill, early-zs kill/update, the blend's enabled and reads-dest masks, the colour buffers.

## air17 (2026-12-12): does the fetch see earlier draws of its own pass?

air16's test boot read real values (the snapshot grew to (0,0,255,255), a read of 0 stays at 128), but a pass loads
what the frame before left, so that shows only that the read sees the PRELOADED picture. `air17_mesa_batches`
(mesa step, pan_job.c panfrost_batch_to_fb_info):
- `/var/sweet/air.args` "air_forceclear=1": no colour target is preloaded; each batch starts from (0,0,0,0). With
  "air_fetchtest=1 air_noblend=1 rwm_xm_blend=0 air_forceclear=1" the snapshot's reds count the draws a pixel got
  in its own batch (128, 192, 224...) if the read sees them, and stay at 128 if it does not. Test boot only.
- "air17: batch with a fetch ..." once per combination (48): size, area, colour buffers and formats, clear / read /
  draws masks, preloaded and valid targets, draw count -- for batches a draw reading its targets went into.
- air16's rt-conversion and draw lines now come once per combination (48 each, "air17: ...", the draw line with the
  colour buffers' formats and what the shader writes); the compile line only for the first 12 shaders.

## air18 (2026-12-12): each colour attachment's own load action

air17's forced-clear boot: reds 191/223/239 inside one batch with nothing preloaded -- the fetch sees the earlier draws
of its own pass. So the read works (preloaded picture and same-pass draws alike) and is not why the vibrant glyphs and
the status bar fail. What the air17 lines show instead: CoreAnimation's passes here carry TWO colour attachments (both
BGRA8, the second as large as the first), and its shaders read one and write the other. Their pinned plug-in keeps only
attachment 0's load action, for every attachment: the second one started each pass with what the last pass left in it.
- `air18_plugin` / `air18_mesa`: struct rwa_draw gains `sweet_clear_mask` / `sweet_clear[8][4]` (appended, both
  copies); render.cpp `sweet_render_action` keeps each attachment's MTLLoadAction and clear colour; the pass's first
  draw clears each attachment the mask names to its own colour (Clear) or to zero (DontCare, attachment > 0 only);
  Load keeps. Only for passes of more than one colour attachment. air.args "air_actions=0": off.
- "air18: pass with N colour attachment(s): [i] fmt F WxH load L store S storage M; ..." once per kind of pass (48).

## air19 (2026-12-13): CoreAnimation's second colour attachment, tested and named

air18 (each attachment's own load action) changed nothing on screen: attachment 1 is DontCare-loaded in every pass, so
what it started with never mattered. The labels say how CoreAnimation uses it here: "A2" = two colour attachments;
"S1" pipelines draw into attachment 1 only (attachment 0's write mask 0); "M1"/"M0" ones take a mask from an attachment;
TatcA2S1Xhf (attachment_clear_frag) clears attachment 1.
- `mtltest-airmrt` (tools/metal2/mtltest.m `mrt_tests`, shaders in mtltest.metal; in /var/sweet/air.allow): eight
  tests of two 16x16 BGRA8 attachments through the air driver, every texel compared -- both written; attachment 1 read
  in its pass, after a load, as half; attachment 0 copied into 1; attachment 1 alone with blending; attachment 1's alpha
  as a mask; attachment 1 over attachment 0. "mtltest: mrt N ...: PASS/FAIL", "mtltest: RESULT mrt N of 8 failed" in
  /var/tmp/sweetmtltest.log. Run by a root.cmd line `run /usr/local/bin/mtltest-airmrt` (it waits for Metal itself).
- `air19_mesa` / `air19_plugin`: each bound pipeline's label goes to the compiler library (sweet_air19_label), and
  Panfrost says once per label and combination "air19: LABEL: reads 0x.. writes 0x.., blend on 0x.. reads dest 0x..,
  N cbuf(s) F/F, textures f,f" (256 lines at most).

## air20 (2026-12-13): HakiOS-MTK's front-end fixes for draws through the uber-shader

rwm_warm=0 (no warm-up) changed nothing: the glyphs are still missing. The pipelines CoreAnimation does not find in
Apple's pipeline library -- 41 of 137 here, the vibrant (Bvcm, Bpld, Bdso), S1 and M1 ones among them -- are built from
the uber-shaders fixed_vert_lph_spc / fixed_frag_lph_cph with their function constants by our compiler library. Three
fixes HakiOS-MTK made for exactly those on the same Mali-G52 and Mesa (mali-native 157adaa, 5c1d6bd, 14-16 November),
ported by `air20_mesa`:
- `compact_vertex_inputs` (air_metal.c): Panfrost writes util_bitcount(inputs_read) attribute descriptors and Bifrost's
  LD_ATTR indexes them by the input's base, so an input the constants turn off left a hole and the inputs after it were
  read from past the table. The read inputs are renumbered without holes, the vertex elements follow. air.args
  "air_nocompact=1": off. "air20: vertex inputs of ENTRY had a hole ..." (40 lines).
- `scalar_known` folds a phi of equal known sources and a select with a known condition.
- an output whose air.function_constant predicate folds to false is not written. air.args "air_nopred=1": off.
  "air20: output N (location L) of ENTRY switched off by its function constant" (40 lines).

## air21 (2026-12-13): CoreAnimation's function constants reach the compiler library

air20 changed nothing on screen, and the recipes said why: every pipeline built from QuartzCore's own functions --
the 26 of the uber-shader (`|fixed_vert_lph_spc|fixed_frag_lph_cph||`) and the blurs -- was built with **no
constant at all** in every fetch (air_fetch20-26). CoreAnimation 16.7 asks `-[_MTLLibrary newFunctionWithDescriptor:
error:]`, and the descriptor holds a copy of the MTLFunctionConstantValues, which carries nothing of what the hooks
kept on the original. HakiOS-MTK found the same on iOS 27 (157adaa: "fixed_frag_lph_cph built with no constant at
all: every fc_has_image, the image count and the blend were zero, so no layer sampled an image"). It fits what the
air19 lines show here: the uber S1 pipelines write colour 0 where Apple's own S1 pipelines write colour 1 (the glyph
masks drawn into nothing), and their image slots are empty.
- `sweet_air_specialize.c` is made from `hk-inject-fc-157adaa.c` (their hooks at 157adaa, MIT) instead of the pin's
  inject.c: a copy of the values keeps what was kept (`copyWithZone:`), so does a descriptor (`setConstantValues:`),
  and "!!fc" lines (80 a process) say how many values reached each function. `fc_generic` is made 0 as theirs
  (air.args "rwm_generic=1" keeps it).
- `air21_plugin` (their a8ad3e2 and 00e3adb): the warm-up hands over a pipeline only for the same constants, a recipe
  is recorded by its whole text, up to 128 constants a stage. "air21: LABEL: N vertex and M fragment constants" for
  the first 60 pipelines built from QuartzCore's functions. **air.args "air_noconst=1": every pipeline with no
  constant again** (air20's builds) -- the way back without a build.
- `air21_mesa`, what the front end met when real constants arrived (157adaa, 1bbe2d5): a pointer phi over an edge never
  taken, a sample of the null texture (zeros), AIR 2.9's read_texture_2d, a NaN LOD bias (0: CoreAnimation samples
  every image with bias(unused_lod_bias), a NaN, and the Mali returns zeros for it), an unbound `constant` buffer
  (zeros).
- air19's per-label line names all fragment texture slots (16) with their sizes ("format:WxH"; a 1x1 of format 53 is
  air_metal.c's blank for an empty slot).

Not ported: a135b47 (bytes the uber-shader's static initializer writes from constants known while translating: a
compile-time saving; one hunk does not apply on our tree). Next if the uber pipelines build slowly.

## air22 (2026-12-13): texture swizzles, and the NIR of QuartzCore's shape pipelines by name

air21 brought the constants (58 a fragment stage, the S1 uber pipelines writing attachment 1 with their image bound),
the wallpaper's red tint went, the glyphs did not. Control Center (photo and snapshot, 13 December): of the animated
CAPackage glyphs only the straight or filled parts are drawn (the Wi-Fi/BT slashes, the lock's body, the record dot);
the curved and stroked parts are not, nor is the battery widgets' ring. With rwm_xm_blend=0 the glyphs stay missing
and the Photos widget's backdrop turns black (gray with it): the in-shader blends give their source only. In Control
Center the drawing is the shape pipelines `...Tcma...Lln...` (1173 of 11214 binds in 11 s), Apple's own modules, no
texture, position + half4 per vertex.
- `air22_mesa` / `air22_plugin` (HakiOS-MTK 1bbe2d5): a descriptor's MTLTextureSwizzleChannels onto the library's
  texture (`rwa_texture_set_swizzle`, exported; the plug-in finds it with dlsym), for -newTextureWithDescriptor: and
  a surface's texture. "air22: texture fmt F WxH swizzled R G B A (descriptor|surface)" for the first 16 that are not
  the identity -- whether CoreAnimation 16.7 swizzles at all.
- `sweet_air_worker.cpp`: air.args **"air_nirdump=SUB1,SUB2"** -- the NIR panfrost is given for a pipeline whose label
  contains one of the words goes to /var/tmp/sweetair-nir-<boot>-<pid>-<n>.txt as a quarantined one's (8 a process),
  each stage ending with "# air22 info: ... needs_quad_helper_invocations N uses_discard N uses_fbfetch_output N".
  Only pipelines built at the draw pass there: with the warm-up on, a recipe's pipeline is built without it (so the
  test boot has rwm_warm=0).

## air23 (2026-12-13): the shape pipelines' draws, vertex by vertex

air22's dumps (air_fetch29): the swizzle line never came (CoreAnimation 16.7 swizzles nothing), and the six shape
pipelines `...Tcma...Lln...` (Control Center's glyphs, the battery ring) are the uber-shader specialized to the
simplest thing: the fragment stage writes the vertex colour premultiplied (`rgb * a, a`), no texture, no derivative,
no read of the target (needs_quad_helper_invocations 0, uses_fbfetch_output 0); the vertex stage is a matrix from
[[buffer(2)]] times a float2 position, and a half4 colour from attribute 3. The shapes are triangles CoreAnimation makes
on the processor; if their curved or stroked parts do not show, the vertices or the draws carry it.
- `air23_mesa`: air.args **"air_drawlog=WORD1,WORD2"** -- each draw of a pipeline whose label holds a word, said once
  per label/primitive/count: primitive, count, start, index size/start/base and range, instances, target, viewport and
  scissor; buffer 2 (the matrix) as sixteen floats; each vertex stream's size, offset, stride and whether the last
  vertex read is past its end; and the first six vertices, each attribute decoded, with the clip position
  c0*x + c1*y + c3. 2000 lines a process, in sweetair.log.

## air24 (2026-12-13): CoreAnimation's lines drawn as the rectangles they cover

air23's draw log (air_fetch30) answered it: every draw of the shape pipelines `...Tcma...Lln...` is **primitive 1,
MTLPrimitiveTypeLine** -- 14 to 1536 vertices a draw, into the screen and into 64x64, 118x182, 167x182, 122x267
targets. They are CoreAnimation's spans: horizontal one-pixel lines with both ends on pixel centres ((0.5, 199.5) ->
(1.5, 199.5)), the coverage in the vertex colour's alpha (0.0095, 0.031...), added up (Badd) or blended; the matrix is
the target's pixels to clip space (2/828, -2/1792, -1, 1), right. Two reasons they drew nothing on the Mali:
- this library's rasterizer state had no `line_width` -- 0, and panfrost puts `rast->line_width` into the primitive
  size;
- the GL path (26-30 November) showed that even at width 1 the Mali leaves these spans out: the battery ring and the
  charging glyph came back only when eagl drew each line as two triangles (fix38, NOTES.md 2026-11-30 23:50).
`air24_mesa` does what fix38 did, in the library: a LINES draw of a pipeline whose vertex stage is fixed_vert_lph_spc
(the matrix at [[buffer(2)]], 2D) becomes TRIANGLES, each line the rectangle from end to end and half a pixel either
side, measured in the target's pixels and taken back through the matrix's inverse; the vertex records are copied
(colour and all) with the position moved, uploaded through the context's stream uploader in place of the stream.
Refused, drawn as lines and said ("air24: the lines of LABEL drawn as lines: why", 8): another vertex stage, two
streams, no float2 position at attribute 0, perspective, instancing. "air24: LABEL: N lines drawn as 2N triangles" for
the first 8 and every 4096th. Both rasterizer states get line_width 1. air.args "air_linequads=0": lines as before.
Cost: the vertices are rebuilt on the processor at each such draw (fix39's span masks were the GL path's next step).

## air25 (2026-12-15): the uber-shader's opcodes folded while translating (HakiOS-MTK a135b47)

`mesa-fixes/air25-static-init-fold.patch`, applied after air24. Source: github.com/oosexgang/xnu-kernel-mtk-helio
a135b47 (MIT); their numbers: that stage 60807 -> 1173 NIR instructions, slowest of 464 recipes 694 -> 79 ms on a Mac.
Here: 40 "slow pipeline" lines in air_fetch32, the worst 1168 ms. No switch: the way back is drop-air24.


## air26 (2026-12-15): GPU time by kind of pass

air.args "air_passtime=1": "air26" lines every 10 s, the 12 costliest kinds of pass (target size, format, first
pipeline). Each pass is waited for, so frames are slower while it is on; off by default. Times include the submit.
Draws only.

## air30 (2026-12-16): the warm-up's recipes brought up to date

The warm-up built the 83 recipes of air_fetch1 (2.5 s at backboardd's start, ~70 of them taken), and every other
pipeline was still built at its first draw, on the drawing thread: 25-260 ms each ("!rwm slow pipeline
draw.PBGRAXm_TimgBdsoA2Xhfn_Isrc: 241 ms"), about 2 s of builds in a backboardd's first half minute (air_fetch44: "36
pipelines in 1253 ms", worst buffer 80 ms; "15 pipelines in 303 ms", worst 247 ms) and again at each app or screen used
the first time ("9 pipelines in 249 ms", frames 75-94 ms apart). Since air21 a recipe is the whole text, constants
included, and backboardd says each one it had to build ("rwr" lines); air_fetch34-44 hold 1080 of them whole, 119 not
in the file. `merge-recipes.py FETCH...` adds them (204 now, air31: 2 more from air_fetch45; the driver reads up to 512, lines up to 8191 characters),
each parsed here with the driver's recipe_parse (air21's 128 constants a stage). No code change: the file alone, which
a drop can carry (usr/local/share/sweet/air/rwm-recipes.txt). Read: "!rwm warm-up: N of N pipelines built in X ms",
"!rwr: N recipes ... used", and "pipelines in N ms" of rwm perf after the start and by hand.

## air32 (2026-12-18): the translations kept on disk between boots

`sweet_air_cache.c` (built into libsweet-air.dylib; patch-air.py `air32_mesa` calls it from rwa_render_create). Each
stage's AIR -> NIR translation, as air_to_nir gave it back, and its air_shader_info are stored in
`/var/tmp/aircache/<library UUID>-v1/<SHA-1>.nir` the first time; later boots read them instead of translating
(air_fetch45: 10.8 s of the warm-up's 14.3 s were the translation). Key: the library's LC_UUID, the stage, the entry,
the module's bytes, the constants handed over, the whole of /var/sweet/air.args. A record is checked (magic, key,
length, SHA-1 of its payload) and removed if anything is off; a new library removes the other builds' directories.
air.args `air_cache=0`: off; `air_cache=2`: written, not read. Read: "air32: pipeline cache in ... (new | kept from
before)" once a process, the "; cache (air32): N read in X ms, N not there, N written" tail of the "!rwm pipelines"
line, "!rwm warm-up: ... built in X ms", and any "!air32:" line. Ideas from HakiOS-MTK mali-native cbf4dcc (their
stage cache, keyed on everything a compile reads) and Mesa's own disk cache (nir_serialize, build identity in the key).

## air34 (2026-12-19): panfrost's compiled variants kept on disk too

With air32's translations read back the warm-up still took 3.0 s, 2.0 s of it panfrost compiling the variants ("416
shader variants compiled in 1978 ms", round 51). patch-air.py `air34_mesa` gives panfrost's own disk-cache calls
(src/gallium/drivers/panfrost/pan_disk_cache.c, empty in this build: -Dshader-cache=disabled, ELF build-id identity) our
store instead: `sweet_air_blob_key/get/put` in sweet_air_cache.c. Key = upstream's (the shader's NIR SHA-1 + the variant
key) plus the library's LC_UUID, the whole of air.args and the whole of kern.bootargs (pushubo=0, scratchregs=0,
widen16=0 change the compile); value = upstream's (binary, pan_shader_info, sysvals) with the two struct sizes in front.
Records `<SHA-1>.pan` beside the `.nir` ones, checked the same way. air.args `air_pcache=0`: off (`air_cache=0` turns
off both). Read: "air34: compiled shaders kept ..." once a process, the "; compiled (air34): N read in X ms, N not
there, N written" tail of "!rwm pipelines", "N shader variants compiled in X ms" (now the lookups' time too), and
"!rwm warm-up: ... built in X ms" (expected ~1 s from the second boot of a new drop, 3 s before).

## air35 (2026-12-19): no memoryless render targets, and what each target costs

Every QuartzCore pass on air has a second colour attachment the size of the first (air18: "[1] fmt 80 720x1604 load 0
store 1"): CoreAnimation's tile scratch, made because the device says it has memoryless targets. HakiOS's device has no
answer of its own (Apple's `_MTLDevice` answers from its table for feature profile 0), and every texture here is real
memory (`storageMode` 0 whatever was asked), so on the Mali the scratch is a full-size image in the tile buffer and
written back to RAM at the end of each pass (panfrost writes back every target whose write mask is on): 4.6 MB for each
full-screen pass. metal2 answers NO since metal7 and QuartzCore then drops the scratch from every pass (NOTES
2026-12-02: fragment time 13.8 -> 6.3 s in the same 79 s replay). patch-air.py `air35_plugin` gives HakiosMetalDevice
`-supportsMemorylessRenderTargets`: NO while SWEET_NO_MEMORYLESS is set, which SweetMTLDriver does for every process
unless /var/sweet/memoryless exists; the abtest token `memless` unsets it (then Apple's answer, or YES where Apple's base
has none). "air35: supportsMemorylessRenderTargets asked, answering N (Apple's table ...: M ...)" once a process.

The chain tag (air6) also gets, for each colour target, its layout (A AFBC, U tiled, L linear) and what the pass does
with it (c cleared, p preloaded from memory, w written back, d discarded), e.g. " rtAw,Uw", and the mach clock in us
(" t123456789", the kernel's time line), so the kernel's slow-chain lines say what a slow pass reads and writes.

## air36 (2026-12-19): the pass timer for one abtest phase

air26's pass timer ("air26: #N WxH fmt F label: passes, ms in all, ms each, max, draws" every 10 s; every pass waited
for, so the GPU is serialised while it runs) can now be turned on by the abtest token `passtime` as well as by air.args
`air_passtime=1`: SweetMTLDriver puts the phase's name in SWEET_AB_PHASE. drop-air36: "200 air+passtime;0 air;replay
45 10" -- the replay measured pass by pass in phase 1, then the usual driver (and the same replay) in phase 2.

## air37 (2026-12-19): does iOS 16 draw into a mip level?

The HakiOS pin (fa0e15f, 12 Nov) draws every pass into level 0 of slice 0, whatever the colour attachment's `level`,
`slice` or `depthPlane` names, and says nothing about it. HakiOS-MTK found after our pin (274cb80, 17 Nov) that the
iOS 27 window server makes its blur by drawing level after level of one texture (each pass sampling the level above);
drawn into level 0, every pass cleared what the next one read and the glass was black. The icons going grainy for
~1 s when coming back from the App Library could be the same thing on iOS 16 (the levels below 0 never drawn, level 0
drawn over). patch-air.py `air37_plugin` only says it: "air37: pass #N into attachment I at level L slice S plane P of
a WxH texture of N levels, format F, load A store B" for the first 24 such attachments, then every 1024th. The level
blits (generateMipmaps) were already said by air13 ("air13: mipmaps N asked"). If lines come, the next step is
274cb80's change (a render surface per level, a pass of that level's size) brought to our pin.

## air38 (2026-12-19): draw into the mip level the attachment names

HakiOS-MTK's 274cb80 brought to our pin. Plug-in: each colour attachment's `level` kept by the encoder
(`sweet_render_level`, beside air18's `sweet_render_action`), carried in `rwm_draw.color_level`, handed to the library
as `rwa_draw.color_level` (appended after air18's fields, in both copies) only when one of the pass's levels is not 0.
Library (`rwa_render_draw`): a render surface per level (`sweet_rt_level[16]`, kept with the texture, made at the first
draw into it, released with it), the pass the size of that level (the smallest attachment's when they differ, Metal's
render area); a level past the texture's last is refused and said. A pass into level 0 is checked and drawn exactly as
before; a pass that only clears still clears level 0 (as theirs). air.args `air_levels=0`: level 0 for all, as before
("air38: ... on/off" once a process). With air37's lines the next boot says whether iOS 16 draws into levels at all.

## air39 (2026-12-19): when CoreAnimation starts a frame, against the frame before's done

Round 58's late frames are commits 18-30 ms after the one before, while the display thread idles in its run loop and
`-commit` returns once our encoding is done; yet the next commit comes only after the frame before is done. Where
CoreAnimation waits is the open question of the CPU phase (completion handlers, its two surfaces, or presentation
feedback in the vsync notification). sweet_air_worker.cpp now keeps each frame's `rwm_command.born` (made in their
`rwm_command_begin`, mach clock in ns like `now_ns`) and counts, for frames in motion, whether it was made before the
frame before was done (CoreAnimation runs a frame ahead: it waits for nothing of ours), within 4 ms after that done (it
waits for it), or later (it waits for something else, e.g. the next vsync): "...; made before the frame before was done
N, within 4 ms after it N, later N (air39)" at the end of the "air10 10s" lines, and "made X ms after the last frame's
done, recording Y ms (air39)" at the end of the late frames' lines. Log only.

## air40 (2026-12-20): air35 off again -- without memoryless targets QuartzCore's masks and backdrops are lost on air

From round 59 on Luca saw square badges, widgets and folders, no dock or folder material, the "Search" pill as a flat
rectangle, no lock-screen clock, no badge numbers, and after a backboardd/SpringBoard restart no wallpaper and no icons.
air's own framebuffer shots (/var/tmp/sweetair-shot-<boot>-<pid>-<n>.txt, `shot2png.py`) settle where it began: round
56 (drop-air34) is whole in all 19 shots (round badges with "1", dock material, lock-screen clock, blurred App Library
folders); round 58 (drop-air35, the first drop with air35) is broken from its first shots, and its later phases (each a
backboardd restart) lose the wallpaper and icons; round 66 (drop-air44) looks the same. So air35's 30 % less GPU time in
round 58 was, at least in part, work QuartzCore no longer did. Every drop since air35 had it (drop-air35 included, which
is why going back to drop-air35 did not help), and the disk being nearly full was a second, unrelated matter.

Apple: a memoryless texture lives only in tile memory for the length of a pass (developer.apple.com, "Choosing a
resource storage mode for Apple GPUs", MTLStorageMode.memoryless). QuartzCore uses its second target inside the pass;
how it draws masks and backdrops without one, and what of that air gets wrong, is not known yet (metal2/PanVK answered
NO since metal7 without this breakage). `air35_plugin` stays in patch-air.py but is no longer called: HakiosMetalDevice
has no `-supportsMemorylessRenderTargets` again, as up to round 57. The scratch target's write-back (~1.5 ms a
full-screen pass) comes back with it; cutting it is to be done another way (e.g. not writing it back).

## air41 (2026-12-20): a new sweetair.log each boot

/var/tmp/sweetair.log only grew and stopped at 16 MB ("[sweetair] log full (16 MB): nothing more is written"); the
fetch keeps the last 1 MB of a file, so fetch63-67 showed the same old lines (backboardd pids 55/211/290/291) and none
of their own boot. `sweet_air_say.c`: the first line a process writes checks the file's mtime against kern.boottime;
a file from before this boot is renamed /var/tmp/air-prev.log (replaced each boot, not fetched) and the boot starts an
empty log.

## air42 (2026-12-20): CoreAnimation's memoryless scratch target not written back (A/B, off by default)

What air35 saved, taken back without changing what QuartzCore draws. The device still says nothing about memoryless
targets (air40), QuartzCore still makes its second, full-screen colour attachment with MTLStorageModeMemoryless, and
the plug-in tells the library so (`sweet_air42_set_memoryless`, "air42: texture WxH fmt F asked memoryless" for the
first 8). The library flags that texture's resource, and panfrost leaves a flagged colour target unwritten at the end
of a batch (`fb->rts[i].discard` in `panfrost_batch_to_fb_info`, pan_job.c) and clears its valid bit, so no later pass
loads garbage back. Metal keeps nothing of a memoryless texture past its pass (Apple, "Choosing a resource storage mode
for Apple GPUs"), so this changes nothing a correct Metal app can see. While on, such a texture also says storage mode
3 (Memoryless), as Metal would, so QuartzCore does not reuse it as a texture that keeps its contents and asks
DontCare as its store action (air18's "store" column).

HakiOS-MTK did the same (8804597, 17 Nov: `rwa_draw.discard_mask` + `pipe->invalidate_resource` at the pass switch)
and turned it off the same day (c562659): the Mali failed fragment chains (status 0x58/0x5b). Reading their code with
panfrost's: each draw ends by binding the empty framebuffer (`rwa_render_draw`, `unbind:`), and
`panfrost_invalidate_resource` works on the batch of the framebuffer bound, so at their pass switch it hit an empty
batch, or a clear-only pass left bound, and could leave a batch writing nothing back (their own note: "panfrost's
invalidate, which takes the batch of the framebuffer bound and makes an empty one when that was flushed, is the place
to look"). air42 uses no invalidate: the choice is made at submission on the batch itself, with its resolve bits;
a batch keeps at least one target written (else none is discarded); only 8-bit RGBA/BGRA single-sample targets are
discarded, since panfrost's discarded-target descriptor forces the tile format to R8G8B8A8 (HakiOS's iOS 27 targets
were RGBA16Float and R32Float; QuartzCore 16.7's here is BGRA8, fmt 80).

Off unless air.args `air_discard=1` or the abtest token `discard` (`air_discard=0` wins). Lines: "air42: memoryless
colour targets NOT written back ... (phase ...)" once a process, then every 10 s "air42: N batches left M memoryless
targets unwritten, K kept (nothing else written), W written back (off)". Check the framebuffer shots of the
"discard" phase against the plain one before keeping it.

## air43 (2026-12-20): step 3 -- the display thread's kept thread at the display thread's priority; where CoreAnimation waits

Kernel 0194's "SWEET WAIT" lines of round 68 (log-area68) watch the two threads 0170 binds to core 6: CoreAnimation's
display thread (priority 54, waits for the CPU ~15 us on average, never over 4 ms) and our kept 16 MB thread that runs
its Metal work (`rwm_on_big_stack`, sweet_air_worker.cpp part 1), named com.apple.coreanimation.display.primary for
0170 then sweet-air-display: **priority 37**, 40-130 ms runnable every 10 s, single waits up to 47 ms behind SpringBoard
(pid 208, priority 46/47) and apps (46/47) that landed on core 6; in the backboardd started after a restart (pid 295)
~1 s every 10 s, longest 204 ms (the 32 % late frames there). Its QoS (user-interactive) is clamped to user-initiated
(37) in a daemon, while CoreAnimation gives its display thread a priority of its own. The display thread waits for the
kept thread the whole time it runs, so CoreAnimation's frame waited at priority 37.

1. sweet_air_worker.cpp: the display thread's kept thread takes the display thread's scheduling
   (`pthread_getschedparam` on the caller when the thread is made, `pthread_setschedparam` in the thread): "air43: the
   display thread's kept thread at its scheduling: policy P priority N asked, set (now ...)". The two never run at once.
   air.args `air_inherit=0` or the abtest token `noinherit`: its QoS alone, as before. Check: the kept thread's "its
   priority" in the SWEET WAIT lines (54 expected) and its runnable time.
2. The CPUs need no clock boost for animations: the A75s run at 1999 MHz (0193) and the A55s at 1699 MHz the whole time
   (no DVFS under XNU here); the CPU lever is which thread runs first.
3. Plug-in (patch-air.py `air43_plugin`): -waitUntilCompleted / -waitUntilScheduled called by CoreAnimation itself are
   counted ("air43: waits by the caller in 10 s: ..."), and the abtest token `earlydone` (or `air_earlydone=1`), a
   measurement as HakiOS-MTK 8804597's rwm_early_done=1, delivers a buffer's completed handlers at submission. The
   buffer and what its draws name stay held until the real fence, so nothing is freed early, but CoreAnimation may
   write into a buffer the GPU has still to read (a wrong frame now and then): only for one phase. If the window server
   waits for completion, air39's "made before the frame before was done" goes up in that phase.

Round 72 (drop-air48): the kept thread ran at 54 and its waits fell from ~100 to ~13 ms every 10 s, but CoreAnimation's
display thread now waits behind it (both 54 on core 6) and late frames stayed 7.6-7.8 %; no wait by the caller at all.
air43 stays on; `earlydone` stays a measurement (one window GPU-bound at 40 %, one broken shot).

## air44 (2026-12-20): the window server's frame in AFBC memory of the GPU's own

The heavy frames (openings, folders, widgets) go back into CoreAnimation's 750x1670 frame ~5 times: a blur reads what
was drawn so far, then drawing goes on. Every pass into the frame loads the whole of it into the tiles and writes it
all back, LINEAR (chain tag `rtLpw`): ~5 MB read and ~5 MB written, ~1.5 ms at the phone's memory bandwidth. At 375 pt
nobody but the GPU reads that frame's memory: SweetMTLDriver's airhook scales it on the GPU into a panel-sized shadow
(720x1604) and the kernel copies the shadow (0156: once a surface has a shadow, its swaps always use it).

1. Library (patch-air.py `air44_mesa`): a presented-size BGRA8 texture over an IOSurface that the shadow pass samples
   (one panel-sized target) is marked; at its next draw its resource is moved into AFBC (16x16 blocks, sparse, tiled
   headers with solid-colour blocks, as CoreAnimation's own scratch `Acw` already is) by panfrost's
   `pan_resource_modifier_convert` (copies what it holds, swaps the BO; samplers and render surfaces follow the
   resource). Every other texture over the same surface, made before or after, gets the same moved resource. Lines:
   "air44: surface N (750x1670) is drawn into the panel's shadow", "... now drawn in memory of the GPU's own: AFBC
   modifier ...; X ms with the copy". The chain tags of those passes become `rtApw`.
2. Worker (sweet_air_worker.cpp section 11): the shots come from the shadow (what the panel shows):
   `/var/tmp/sweetair-shot-<boot>-<pid>-<100+n>.txt`, 5 s after the first move and then every 20 s (round 73 took none:
   the display's surfaces are left to the kernel and were not in the buffer's invalidated list the shot looked in; now
   the record keeps them apart). SweetMTLDriver's own shots (n 0-7) read the moved surface's old memory and
   stay at the frame before the move in such a process. "air44 10s: ..." lines.
3. Off unless air.args `air_fbafbc=1` or the abtest token `fbafbc` (`air_fbafbc=0` wins), and only when presented
   scaled (panel != presented in sweetmali.fbshadow). Sources: Arm, AFBC ("up to 50 %" less bandwidth) and the Vulkan
   best-practice AFBC sample (-33 % write bandwidth measured); Mesa "panfrost: add resource modifier conversion"
   (mesa-commit, January 2021).

Round 73 (drop-air50, air+fetch73 / log-area73): both frame surfaces moved (3.0-3.1 ms each, AFBC 0x800000000000351,
tiled headers, YTR, 5460 KB), chain tags `rtApw` for 750x1670, 0 faults and 0 resets. No clear gain: GPU per 256 chains
median 137 -> 129 ms, but in the replay windows the fragment chains over 1 ms took ~10 % more in all (~300 -> ~330 ms
every 10 s, >5 ms 23 -> 30), and late frames stayed 5-9 % (the first window after the restart 30 %, 54 GPU-caused, the
restart's own heavy frames). So the framebuffer passes are not limited by memory traffic: the GPU time is in the
shading. air44 stays off.

## air45 and air46 (2026-12-20): the blurs' shaders, measured and read at 16 bits

Luca (20/12 16:12): with Reduce Transparency the openings stutter less, so the blurs are the cost. Round 73's heavy
frames (13+ passes, the blurs' downsample_4/8, narrow_blur_7..27 and single_pass_blur_3 passes) take ~14 ms of GPU
(queue included), and the kernel's 0178 line says the GPU is busy on the fragment slot only ("slot 0 132, slot 1 6" of
138 ms; the two slots never at once): it is shading, not geometry, memory (air42, air44) or the CPU (air43).

- **air45** (patch-air.py `air45_mesa`, measure only): bifrost_compile.c keeps Mesa's own shader-db statistics of every
  variant it compiles (bi_print_stats: arithmetic, texture, varying and load/store cycles, registers, threads), and
  pan_shader.c says them once per fragment variant with the Metal function's name: "air45: narrow_blur_23_frag_lph
  (bin XXXXXXXX, N bytes, R registers): fragment shader: ... cycles, ... arith, ... texture, ... vary, ...". Only at a
  compile: the first process of a new build compiles everything (the records of the other build are removed), and a
  phase with air46 compiles again what it changes. At most 700 lines a process.
- **air46** (patch-air.py `air46_mesa`, sweet_air_cache.c `sweet_air46_on`): air_to_nir.c widens every 16-bit varying to
  32 bits on both sides (HakiOS-MTK's fix of 24 October, needed: Bifrost's vertex stage stores 32-bit varyings only,
  bifrost_compile.c bi_emit_store_vary, and a flat load is 32-bit only, bi_emit_load_vary). The fragment side's
  interpolated `half` inputs are now also marked mediump: Panfrost then does what it does for a GLES mediump varying --
  F16 in memory (pan_collect_varyings.c), the vertex stage still storing 32 bits through the descriptor's conversion
  (pan_cmdstream.c takes the consumer's format for both), and the read at 16 bits (nir_lower_mediump_io in
  bifrost_preprocess_nir), except flat inputs and texture coordinates (bi_fp32_varying_mask, VAR_TEX wants fp32).
  Source: Arm's Mali GPU performance counter guide, varying unit: "Each data path can interpolate a scalar 32-bit value
  or a vec2 16-bit value in a single cycle ... 32-bit interpolation is half the performance of 16-bit interpolation";
  Mesa's shader-db model (bi_print_stats) counts 16 16-bit channels a cycle. Metal's `half` is 16 bits on Apple's GPU,
  and the vertex stage's values were half already, so nothing finer than what CoreAnimation asked for is lost.
  Off unless air.args `air_fp16vary=1` or the abtest token `fp16vary` (`air_fp16vary=0` wins); the translation records
  (air32) carry the switch in their key, so two phases of one boot do not share them. Lines: "air46: a fragment
  shader's interpolated half inputs ..." once, "air46: FUNCTION reads NAME (halfN, interpolated) as mediump" (8).

## air47 (2026-12-20): the layer shader's code, dumped, and which variant each pipeline draws with

Round 74 (air26 + air45): ~46 % of a heavy frame's GPU time is the main 750x1670 pass (~36 draws), nearly all drawn by
QuartzCore's layer shader `fixed_frag_lph_cph` (117 variants by function constants), which is arithmetic-bound (median
0.92 normalised arithmetic cycles, range 0.08-5.6). The blurs' own shaders are cheap. To cut that arithmetic we have to
read it, so air47 adds two read-only things:

- `air47: LABEL uses bin H` (pan_cmdstream.c, beside air19), once per CoreAnimation pipeline label and fragment variant,
  at most 600 a process. H is the FNV-1a hash of the variant's binary, the same as air45's `bin`, recorded in
  `panfrost_shader_get` for compiled and disk-cache variants alike and keyed by the GPU address the binary was uploaded
  to (Mesa's variant array can move, the upload does not). With air26's costly labels this gives the variant's code.
- With the abtest token `shaderdump` (or `air_shaderdump=1` in /var/sweet/air.args): each fragment variant compiled
  is appended to `/var/tmp/sweetair-dump-PID-N.txt` (N 0-3, a new file past ~950 KB, because the fetch outbox keeps a
  file's last 1 MB): `##### bin H name, bytes, registers`, the air45 stats, the NIR as Bifrost's backend left it
  (`nir_print_shader`, after Panfrost's and Bifrost's NIR passes) and Bifrost's disassembly (`disassemble_bifrost`,
  linked through libpanfrost_bifrost_disasm). This is what Mesa itself prints with `BIFROST_MESA_DEBUG=shaders`
  (src/panfrost/compiler/bifrost_compile.c, `BIFROST_DBG_SHADERS`), written to a file instead of stdout. Compiles
  happen in the first process of a new build (air34 cache), so the token goes on phase 1.

Outbox: the dumps sort before `sweetair-known.txt` and `sweetair.log`, so they are kept; up to ~3.8 MB more pushes out
the same amount at the tail, which is the stale `sweetshot-NN` files (6.5 MB in fetch74).

## air48, air49 and air50 (2026-12-20): the visual defects left (Luca's choice after round 75)

Round 75 showed the layer shader already tight and the GPU near the chip's pixel rate, so the GPU work turns to what is
drawn wrong.

- **air48** (plug-in, their metal/import.cpp + texture.cpp): an A8 surface ('A008', MTLPixelFormatA8Unorm 1) that a
  shader reads is copied into the library's own A8 texture, as their copy-in road (24/10) does for formats 80, 81, 70,
  30 and 10. Round 75 refused a 750x1670 'A008' surface ~60-120 times ("no drawable: pixel format 1 ...", printed at
  powers of two) while the wallpaper gallery was open, and QuartzCore got no texture at all: in place it cannot work,
  750-byte rows are not 64-byte aligned, which Panfrost requires for linear imports on v7
  (src/panfrost/lib/pan_layout.c, format_minimum_alignment / pan_image_layout_init).
- **air49** (worker): the top 100 rows of the window server's frame at full size, `sweetair-shot-<boot>-<pid>-<200+n>.txt`
  (shot2png.py reads them), 10 s after the first frame and every 30 s, 6 at most: the status bar's battery, whose
  second white bolt (Luca 19/12) is too small to read in the one-in-4 shots.
- **air50** (Mesa, pan_cmdstream.c before each direct draw): a ring of the last 24 draws (CoreAnimation label, pass
  target and size, batch, what the fragment shader writes and reads, both targets' blend func/src/dst factors and write
  mask, vertices, scissor, viewport). The first draw whose label has "Bdot" (destination-out, rgb 0/5), and up to 4 a
  process, writes the ring and the 12 draws that follow as "air50:" lines: how QuartzCore builds the charging bolt's
  knock-out (into its second colour target, "A2S1", read back by framebuffer fetch, "M1").

## air51 and air52 (2026-12-22): a crash in the copy-in road, and why CoreAnimation starts frames late

- **air51** (Mesa, pan_resource.c `panfrost_ptr_unmap`): a texture written whole 8 times goes from 16x16 tiles to rows in
  the memory it already has. Rows are aligned to 64 bytes and tiles to 16 texels, so with 1 or 2 bytes a texel (LA08, and
  A8 since air48) an unlucky width needs more room in rows. 25.0.7 only asserts that it does not; Mesa 26.3.2 makes a
  larger buffer there, and so do we now. backboardd died of it in round 79 (a write to the first byte past a mapping).
  `air51:` lines name each such texture (16 a process) and say whether the rows would have left the buffer's pages.
- **air52** (worker, log only): the calls that led to each command buffer, taken at `-commandBuffer` on CoreAnimation's own
  thread. `air52: road N, from the inside out: IMAGE+0xOFF ...` once a road, and every 10 s how many frames in motion each
  road made before the frame before was done, within 4 ms after it, or later (air39's three times).
- `tools/sweetqc` (built here, run by drop-metal's `rootcmd`): the phone's own QuartzCore and IOMobileFramebuffer as they are
  mapped, zlib + base64, in `/var/tmp/sweetair-qc-*`, once. To read when CoreAnimation draws a frame ahead. Its output is
  Apple's code: it stays on the phone and in the fetch, never in git or in an artifact.

## air53 (2026-12-23): less CPU for a frame, in the shim

Round 80's samples (display thread + sweet-air-display, 1980 while running): 11 % in kernel calls of the GPU client, 6 % in
`drmIoctl` itself. Both in tools/panvk-ios/sweet-drm:

- **WAIT_BO answered here** (with kernel 0212): ~26 a frame, 16 us each, all of them Mesa's buffer cache asking whether a
  kept buffer is still the GPU's. The kernel's replies now carry each SUBMIT's chain number and the newest chain ended on
  each slot, so the shim compares by itself. "air53: N more from the chains the kernel says are over" in
  sweetdrm-time.log. With an older kernel everything is asked as before; `bo_idle=0` in the environment turns it off.
- **The chain log written 64 KB at a time**: every SUBMIT's line was flushed, 24 write()s a frame. A hang's report asks for
  the lines still in memory first (`sweet_drm_chain_flush`).
- The build prints the libraries' function names into its log (xz + base64); `tools/air/names.py` puts them on metal19's
  offsets, so the next fetch says which functions of Mesa and of the driver a frame's CPU time goes to.

## air54 (2026-12-23): triangles sorted into the right bin sizes

The GPU's tiler sorts each triangle into a bin of one of a few sizes; every 16x16 tile then walks all the triangles of the bins
it lies in. This GPU keeps two sizes only (TILER_FEATURES of the G52 MC2: 2 levels; PanVK 26.2.7's dump on this phone shows
the mask of two, 130). Mesa 25.0's choice was written for eight ("reuse tiler hierarchy mask selection from panvk", 25.0.0):
the largest that cover the target, 512 and 1024 pixels here (0x60), so 1024 tiles or more walk every triangle, however small.
Mesa 25.2.0 corrects it ("spread hierarchy mask bits out when max_levels < 8"): 0x82 for two levels, 32 and 2048 pixels.
Before 25.0 it was 0x28 (128 and 512).
What it cost, round 80 (the kernel's times of the chains, joined to the driver's tags by address and time): passes of 9 draws
on the widgets page 17.3-20.8 ms, against 1.7 ms for passes with as many draws elsewhere; they hold the battery widget's ring,
six draws of 768 one-pixel lines, 9216 triangles since air24: ~1300 cycles a triangle, whatever its size (fix38 had seen the
same on the GL path: "the cost goes with the primitives, not the pixels").
- `air54_mesa`: `sweet_tiler_levels()` in pan_job.c in place of 25.0's choice, 25.2's table.
- air.args "air_bins=0": as Mesa 25.0; "air_bins=0x28": that mask always (`air_levels=` is air38's mip levels).
- abtest token `bins`: for the process's first five minutes 0x82, 0x84, 0x88, 0x28 in turn, a quarter of a second each, then
  0x82 alone: which of them suits this phone's scenes is then in one boot's chain times. The chain tag has each pass's mask
  (" h82").
- One line a process: "air54: the GPU sorts triangles into 2 bin sizes: mask ...".

## air55 (2026-12-23): the line shapes' vertices written once

air24 rebuilds CoreAnimation's spans on the processor: ~330 lines a frame on the home screen, ~14000 on the widgets page (the
ring's 4608 in each of three passes). Each line took a square root, divisions and twelve memcpy's into a malloc'ed copy, then a
second copy into the upload buffer. Spans as CoreAnimation makes them (no indices, 16-byte records with the position first, a
matrix without rotation, level lines) are now written straight into the upload buffer, with the half pixel worked out once:
the same six vertices in the same order. Anything else takes the old road.

## air56 (2026-12-23): the scaling pass no longer loads the old picture

Every frame ends with one triangle that scales CoreAnimation's 750x1670 to the panel's 720x1604 (SweetMTLDriver's airhook). It asks
MTLLoadActionDontCare, but air18 takes DontCare as a clear only for attachments after the first, so the target's old picture,
4.6 MB of linear memory, was read back into the tiles and drawn over: round 81's tag is "rtLpw", 1.2-1.5 ms. Now the pass begins
with a clear ("rtLcw"). "air56:" says so once; air.args `air_noload=0`: as before. To read: the time of the "720x1604" chains.

## air61, air64 (2026-12-23): withdrawn

After App Library -> home the text stays grainy for up to 0.7 s (Luca): the backdrop behind the library is a copy of the screen at a quarter
of its size (a backdrop layer's `scale`, "0.25 typically", https://gist.github.com/torarnv/8b915957196d1a88e6e2fa81c67be8cb), and it is still
copied, blurred by next to nothing and drawn back in the last 20-25 frames. air61 and air64 wrote an override of that scale into
CoreAnimation's Metal context, where the copy reads it. On the phone (rounds 85 and 86) the number was written and the copies stayed at
a quarter, so `sweet_air_grain.c` is gone; air67 below does it without CoreAnimation. The names of CoreAnimation's blurs, by the sigma in
pixels of the copy (gaussian_blur in QuartzCore): under 0.045 none, to 0.775 sb3, 1.25 nb7, 1.94 n11, 2.64 n15, 3.37 n19, 4.1 n23.

## air62 (2026-12-23): buffers in steps

`panfrost_bo_create()` rounds to 4 KB, so a picture that grows a little every frame (the notification centre's list) never finds a
freed buffer again and asks the kernel for a new one of 3-5 MB each frame. Over 64 KB sizes now go in steps of an eighth of their
power of two; freedreno and iris do the same with four steps ("power of two buckets was too wasteful of memory",
src/freedreno/drm/freedreno_bo_cache.c). At most an eighth more memory for those buffers.

## air63 (2026-12-23): names in the list of passes

The tag of each pass of 40,000 pixels and more ends with CoreAnimation's names for its first and last draw's pipelines, without
"PBGRA": " nXm_Tn11A2Xhf_Isrc~Xm_TimgA2Xhf_Isrc". air50 (a 300-character line made for every draw, for the battery's double bolt) is
no longer applied: what it had to say is in fetch84's log, and it cost some 0.2-0.8 ms of processor time a frame.

## air65, air66 (2026-12-23): what has not changed is not drawn again

The home screen's own pass (wallpaper, icons, labels; 750x1670, 37-46 draws) takes 6.3-6.5 ms of the GPU in every frame, while a gesture
moves something above it that is drawn later. `sweet_air_keep.h`: in the window server each draw of a pass of the screen's size is held
back until the pass is over, with everything it depends on by content (uniforms and vertices byte by byte, textures by the number of
their last writing, pipeline, blend, scissor). If the first draws are the ones of the frame before, the picture they leave is copied out
once and from then on drawn in their place as one quad without blending; the rest is drawn as before (air65). The pass's old contents are
not loaded when the first draw covers all of it (air66). The same idea as Android's cached layers and Chrome's damage tracking, below
CoreAnimation, which here draws every layer again for each frame.

- It checks itself, four times a boot at most and 30 s apart: the draws are made as well, strips of both pictures are read back, and
  with one pixel off it is off for the rest of the boot ("air65: check").
- What it cannot follow ends the comparison there: a draw that samples a surface of another program, reads back, compute, a second
  screen-size attachment, a pipeline that blends into what is under it from the first draw.
- "air65 10s:" lines: passes seen, begun with the kept picture, draws and pixels saved; "air65: as before up to draw N ... the next
  differs in X" says what stops it. air.args `air_keep=0` or the abtest token `nokeep`: as before; `air_keepcheck=0`: no checks.
- Tried off the phone with HakiOS's software renderer (tools/mesa/host-air.sh), the same made-up scenes drawn with it and without:
  22,000 frames, every pixel of both attachments the same; 21 of 23 mistakes put in on purpose found (of the other two one changes
  nothing, and indices that change alone are too rare in those scenes to show).

## air67 (2026-12-23): a backdrop whose blur has all but gone, at full size

`sweet_air_sharp.h` (its head says it all). CoreAnimation goes on drawing its small copy; the library knows the four passes by what they are
made of (screen; copy "Tds4"; smallest blur "Tsb3" and its colours; drawn back over the screen), paints the screen pixel for pixel into a
picture two or four times the copy's size, repeats the backdrop's own fills and colours on it at that size, and puts it in the place of the
blurred copy in the last pass. The blur left out has a sigma of at most 3.1 pixels of the screen. The rule that a blur this small is not worth a
smaller copy is also Flutter's: up to a sigma of 4 pixels its blur works at full size (CalculateScale in
impeller/entity/contents/filters/gaussian_blur_filter_contents.cc).

- Sharp at once when an animation begins with it. Notification centre: the same, two to one.
- Round 87 on the phone: the picture was right (0.21 of 255 from CoreAnimation's own copy) and hardly ever used, 5 frames in 10 s at best
  and none after App Library -> home. An encoder keeps its textures from draw to draw, and the draw that puts the colours on the blurred
  copy still had the copy bound, which its shader does not ask for: it was taken for one that samples the copy once more, and the frame left
  as it was. **air68** counts only the textures a shader has (`sharp_reads`). The bench binds them as CoreAnimation does now, and shows the fault
  with the old code (24 cases of 36).
- Round 89 on the phone: every frame with the smallest blur was right (0.20 of 255), and the grain still came back now and then, with the home
  screen seen to shift by a pixel when it did not (Luca). **air69**, three things:
  - The very last frame of an animation has no blur left at all: CoreAnimation leaves pass 3 out, puts the colours on the copy and draws that
    back. air68 did not know that road. The frame came at the end of 2 animations of 3 and in one stayed on the screen for 250 ms.
  - The step from the last wider blur (sigma 5 pixels of the screen) to none at all fell on the home screen's last movement: in Luca's video of
    round 87 the icons still move by 1.7 pixels in the first 80 ms after it. What CoreAnimation asks for there is a blur that goes on
    narrowing, 3 pixels to less than one. It is now drawn: the copy, stretched by a cubic B-spline, over the sharp picture, thinner in each
    frame, none after 150 ms.
  - Where the picture comes back on the screen is read from the vertices of the draw that lays it there, and put right if it is not where it
    was taken ("air69: ... lays the copy ... back").
- Round 90 on the phone: no grain any more; the home screen still seen to shift (Luca), and that was air69's own doing. CoreAnimation's vertex
  stages multiply a texture coordinate by `texmat.xy` and add `texmat.zw` ([[buffer(3)]]; the same line is in QuartzCore's GL shaders, as text):
  the picture's size, and the border of one that has one. air69 read the vertices only, so a copy with its pixel of border seemed to come back
  4 pixels of the screen away. **air70**:
  - The texture matrix is read as well.
  - What the vertices say then (six lines of round 90): CoreAnimation draws the backdrop smaller about its middle while it is blurred, 0.39 %
    in the first frame of the smallest blur, three quarters of that in each frame after it. air69 left those frames alone ("stretched"),
    and as soon as less than a quarter of a pixel of it was left, some 11 frames later, it painted the picture 4 pixels aside, until the backdrop went.
  - The draw now gets a texture matrix of ours. Of the shrinking there is left what fits its square: 95 % in the first of those frames, 53 % of
    the next one's, 29, 16, 8, and none after some 100 ms: from there on each pixel is where it is without a backdrop. It depends on
    nothing but what CoreAnimation asks for, so it does not jump when the finger turns round. At 0.4 % and more: CoreAnimation's own.
  - "air70: ... lays the copy ... back" (24 a boot): vertices, texture matrix, how far the edges are away, how much of that is left.
- Round 91 on the phone: still seen to shift. Luca's video, frame by frame: for 0.28 s all icons and labels stand 4 pixels of the screen right of and
  below their place, then jump back. air70 had read CoreAnimation right and the bench had it wrong: the smallest blur (Tsb3) **leaves the copy's
  border out**, its first pixel is the copy's second. So the texture matrix has no offset behind a blur and one (1/190, 1/420) when the
  copy itself is drawn back; one layout was taken for both. **air72**: where the blurred copy begins in the copy is read from the blur's own
  vertices; the draw that lays it back must put the picture's middle within half a pixel of the copy where it was taken, else the other
  beginnings (0 to 3) are tried, else the frame stays CoreAnimation's; the backdrop's fills and colours in the big picture move along.
  "air72:" lines. The bench does pass 3 as the phone does (`LAG=1`): with air71's header 68 cases are 4 pixels aside, with air72's none.
- "air67:" lines in sweetair.log: on or off, each thing it did not know (24 a boot) and the comparison with CoreAnimation's own copy on the
  phone; "air67 10s:" how many frames. Its passes are 760x1680 in sweetdrm-chains.log. air.args `air_grain=0`, token `nograin`: as before.
- About 1.5 ms of the GPU in those frames.
- Tried off the phone with HakiOS's software renderer: a made-up CoreAnimation with these passes, both sizes, borders 0-2, colours, overlays,
  a scissored screen, a screen drawn into in between, no blur pass, a backdrop shrunk by 0 to 2 % (vertices and texture matrix as on the phone), the narrowing blur against a
  B-spline worked out on the processor: at most 1 of 255 from the same scene with a full-size backdrop, everything not known as it was; and 1,900 of the kept picture's random frames again, with this in front.
- **What a heavy frame is made of (air71)**, `sweet_air_frame.h`; it changes nothing. By hand 457 of 21,900 refreshes were missed for the GPU
  (round 90), and in those seconds it works without a pause. So the command buffer after one with four passes of the whole screen or more is
  written down: "air71: frame N, sent at T us" (T is the kernel's clock, to be put beside its "SWEET MALI: chain" lines), then a line for each
  pass: size, screens asked for, what a kept picture spared, and the draws in their order, `name=screens` or `name+screens` (drawn over what
  is there). At most one every 3 s, 240 a boot, in the window server only. Off: `air_frames=0` in air.args.
- `keep` (air65) now compares what a draw reads of its uniforms by halves of a word: a 16-bit number has the last draw's rest beside it,
  and that rest had ended every comparison at the fourth or fifth draw.

## air73 (2026-12-24): the drawing thread writes no files

Kernel 0224 follows a late picture back to what it waited for. In 24 of its lines of round 91 that was `close()` in `sweet_air_line`: a line of our
log, for up to 46 ms of one picture. Each line was an open, a write and a close, and at each close HFS gives back the blocks a file
does not need: a change of the volume, which waits for whoever else is changing it.

`tools/panvk-ios/sweet-drm/sweet_later.h`: a line is copied into a list without locks, and a thread of its own (lowest class but one) writes
what has come together, to files it leaves open. At most 2 MB wait; what is beyond is left out, and the file says how much. At
exit() the rest is written first. In it now: sweetair.log (window server only; the tests write as before, they want their last line when they fall
over), and in the shim, for every program, sweetdrm.log, sweetdrm-time.log and the lists of passes. Tried on Linux: eight threads, three
files, under the address and thread sanitizers (every line there, whole and in order; nothing lost but what the file says).

air74, in `sweet_air_frame.h`: "#" beside a draw that is said to go over what is there and hides all of it (a fill whose alpha is 1), and "~N", the
pixel format of the picture in a large draw. What is below such a draw is drawn for nothing, and a heavy frame has 9 to 12 screens.

The Metal side has these lines too, so it changed for the first time since drop-air58: `air-metal.yml` builds it alone, on whichever
Mac answers first, and `air-linux.yml` takes it by the digest of its sources.

## air75 (2026-12-24): the fills that begin a pass become its clear

`sweet_air_keep.h`. The lines of air71 on the phone (39 heavy frames of round 91): the screen's pass begins with five fills, one over the other, each opaque and
as large as the screen. With a kept picture (air65) they cost one screen of drawing, without one (by hand, where little stays the same) five,
of the ten to twelve such a frame draws. CoreAnimation asks for source-over, so the GPU cannot tell that they hide what is below and draws them
in full. Now a fill at the start of the pass that gives every pixel one opaque colour is not drawn: the next draw begins the pass cleared
to that colour, which costs a tile of the Mali nothing and loads nothing.

- Which fills: CoreAnimation's name for one ("Xm_A2Xhf"), all its vertices of one colour with alpha 1, rectangles over every pixel (the
  rules of air66), and shaders whose code hands the vertices' colour through as it is (`sweet_keep_hands_on`; "air75: ... is not looked
  at" when it does not, 4 a boot). If nothing follows, or something it uses is about to change, the fill is drawn after all.
- "air65 10s:" says how many ("N fills of the whole screen left to the clear of M passes"). Off: `air_wipe=0` in air.args, token `nowipe`.
- Bench (the random frames of air65, three in four beginning with one to five such fills): byte for byte the same with colours of 0 and 1, and 1 of 255
  apart at the most with others (the renderer there keeps a clear's colour unrounded). Address and undefined-behaviour sanitizers clean; the
  scenes of air67 to air72 as before.

## air77 (2026-12-24): what colour a fill gives is worked out by the processor

`sweet_air_fill.h`, `sweet_air_keep.h`. On the phone air75 never acted: "PBGRAXm_A2Xhf is not looked at: its fragment stage shows input 0, its
vertex stage hands on the colour in 0". It wanted shaders that hand the vertices' colour through untouched, and CoreAnimation's do sums with
it. Now both stages of a fill's shader are written down once, step by step, from their NIR (constants, vertex data, buffers, uniforms, sums;
no texture, no branch), and when a fill comes the steps are done for each of its vertices with the same function Mesa folds constants with
(`nir_eval_const_opcode`). If all vertices give one position-independent colour with alpha 1, that is the clear's colour.

- Refused, with the reason in the log once for each shader ("air75: ... is not looked at: its fragment stage: ..."): a texture, a branch that
  is left after Mesa's own clean-up, an input other than colours, more than 6 vertices, a colour outside 0 to 1.
- Bench: the scenes of air75 with its own shaders and with harder ones (halves, a sum there and back, a comparison and a choice, the colour
  times an element of the matrix): the same fills left to the clear as with the plain ones, the pictures as before (1 of 255 at the most).
  Address sanitizer clean, nothing lost. Off as air75: `air_wipe=0`.

## air78 (2026-12-24): the shaders as the phone has them

`sweet_air_keep.h`. air77 did not act on the phone either: "PBGRAXm_A2Xhf is not looked at: its fragment stage: store_deref; its vertex stage:
store_deref" (fetches 97 and 101). panfrost lowers inputs and outputs itself and is handed them as variables, the benches' softpipe is handed
them lowered; what looks at a shader now lowers them first, in its own copy. The bench handed the variables says the phone's line with
air77's file; with this one the same fills go to the clear as before (374 of seed 11, 227 of seed 12), 1 of 255 apart at the most.

## Built on Linux (2026-12-23)

`tools/air/linux/build.sh` compiles libsweet-air.dylib with clang and lld 18, no Mac and nothing of Apple's SDK: libc, libc++ headers
and libSystem's symbol list from the Zig compiler (PyPI ziglang 0.13.0), libc++'s exports from LLVM 14's own list for Apple
(`libcxx/lib/abi/arm64-apple-darwin...abilist`, the release iOS 16 carries), the 17 calls of IOKit, IOSurface and CoreFoundation
declared by hand. Against drop-air58's, built by a Mac: Mesa's configuration gives the same 138 answers, the exports are the same,
what dyld binds is the same but `___chkstk_darwin` (Apple's clang probes large stack frames), the segments and the ad-hoc
signature have the same form. `air-linux.yml` puts it beside the Metal side of an air-ios run (libsweet-air-metal.dylib needs
Apple's headers) or, if that side's sources changed since, of an air-metal run.
