# air: HakiOS-MTK's Metal driver on our kernel (round air1, 2026-12-05)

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
| `/var/sweet/air.allow` | air-ios.yml | processes that get it (one name a line); default `mtltest-air`, `mtltest-airqc` |
| `/var/sweet/air.args` | (optional, by hand) | words added to their boot-argument switches: `rwm_finish=1`, `air_inplace=0`, ... |
| `/var/tmp/sweetair.log` | | everything the driver and the library say (their `kern.hakios.say`), "[process pid] text" |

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
  -commit every surface a command buffer reads or draws in place is cleaned and invalidated (`sweet_air_clean_surface`
  in their surfaces.cpp, called from rwm_sampled_add and rwm_command_commit), as metal2 does at commit. Not yet shared
  among cores or skipped for unchanged surfaces. `air_noclean=1` turns it off (what it costs).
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
