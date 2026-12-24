# tools/metal2: Metal on metal2vulkan + PanVK (phase 2 of docs/METAL-PANVK.md)

- `bridge/NativeMetalBridge.rs`, `bridge/NativeMetalObjects.rs` and their headers: the native Metal bridge of
  NativeMetal (UniXNU), MIT (`bridge/LICENSE`), as ios-flame adapted it for iOS 16
  (https://github.com/NWylynko/ios-flame, `phone/metal2/bridge`, MIT). Our changes: in the self-test, compute, render
  and import failures are recorded instead of ending the run; the runtime's newer interface (below).
- `bridge/NativeMetalMore.rs` (metal50): what 3D programs need beside that: argument encoders, resources named for them,
  indirect draws and dispatches, viewports and scissors by the array, tessellation, reflection as JSON. Its shape follows
  AdrenoMetal (https://github.com/UniXNU/AdrenoMetal c9ebd2f, MIT), written for the same runtime.
- metal2vulkan itself (https://github.com/steelbrain/metal2vulkan, GPL-2.0-or-later OR LGPL-3.0-or-later) is fetched by
  `.github/workflows/metal2-bridge.sh` at the pin 779eb522b (20 November 2026) and linked statically. That is the last
  commit with the runtime that adapts itself to the GPU; the one after it asks for Vulkan features PanVK has not got on a
  Mali-G52. A draw costs the processor about an eighth of what it did at the pin before (720ef1ce, 14 October). A shipped
  binary that contains it must come with its source (the pin and these patches).
- `bridge/patches/`, under metal2vulkan's licence: 0002 and 0006 are UniXNU's, moved to this pin; 0100 is ios-flame's (memory
  in blocks of 8 MB); 0103 is ours (the runtime's system calls for macOS are iOS's too: without it nothing compiles).
  UniXNU's 0001, 0003, 0004, 0005 and ios-flame's 0101 are in the runtime by now, or not needed.
- `NativeBridgeMetalFrontend.mm/.h`: NativeMetal's Metal frontend (MIT) as ios-flame patched it for iOS 16, with our changes
  (each marked with its metalNN). `NativeBridgeMetalMore.inc`, included by it: the calls 3D programs make and it had none
  for (metal50); what is AdrenoMetal's is named at its head. A call still without an answer is logged once
  ("native-metal: ...: not supported").
- `SweetMTLDriver.mm`: the Metal plugin (phase 3), after ios-flame's `SweetMetal2.mm` (MIT). It is our bundle and
  class (kernel patch 0126), uses PanVK, and gives devices only to the processes in `/var/sweet/metal.allow`
  (default: metaltest, mtltest). `/var/sweet/panvk.env` sets switches for the Vulkan driver and the runtime, one
  KEY=VALUE a line (SWEET_, PAN_, MESA_ and METAL2VULKAN_ names only): SWEET_GPU_DESC=1, SWEET_NO_UAB=1 and
  SWEET_NO_HOSTPITCH=1 take back PanVK's patches 3m, 3n and 3o (tools/panvk-ios).
- `mtltest.m` + `mtltest.metal`: compute, render and 100 repeated renders through `MTLCreateSystemDefaultDevice()`.
- `mtltest3d.m` + `mtltest3d.metal`: small pictures with known results, a scene of 1203 draws a frame, a shader from its
  source; once for each build of it (`/var/tmp/sweetmtl3d.log`).
- `m2vtest.c`: the bridge's self-test runner, after ios-flame's `phone/metal2/m2vtest.c` (MIT), using PanVK
  (`/usr/local/lib/libvulkan_panfrost.dylib`) and logging to `/var/tmp/sweetm2v.log`.

Built by `.github/workflows/metal2.yml`: the bridge on Linux (about ten minutes, kept for as long as it does not change), the
Objective-C++ and the shaders on a Mac.
