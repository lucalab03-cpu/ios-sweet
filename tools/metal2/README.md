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
  0104 is ours (metal52: a buffer's Vulkan address, whether a pipeline's functions write memory).
  UniXNU's 0001, 0003, 0004, 0005 and ios-flame's 0101 are in the runtime by now, or not needed.
- `NativeBridgeMetalFrontend.mm/.h`: NativeMetal's Metal frontend (MIT) as ios-flame patched it for iOS 16, with our changes
  (each marked with its metalNN). `NativeBridgeMetalMore.inc`, included by it: the calls 3D programs make and it had none
  for (metal50); what is AdrenoMetal's is named at its head. A call still without an answer is logged once
  ("native-metal: ...: not supported").
- `SweetMTLDriver.mm`: the Metal plugin (phase 3), after ios-flame's `SweetMetal2.mm` (MIT). It is our bundle and
  class (kernel patch 0126), uses PanVK, and gives devices only to the processes in `/var/sweet/metal.allow`
  (default: metaltest, mtltest). `/var/sweet/panvk.env` sets switches for the Vulkan driver and the runtime, one
  KEY=VALUE a line (SWEET_, PAN_, MESA_ and METAL2VULKAN_ names only): SWEET_GPU_DESC=1, SWEET_NO_UAB=1 and
  SWEET_NO_HOSTPITCH=1 take back PanVK's patches 3m, 3n and 3o (tools/panvk-ios); SWEET_HOST_INDICES=0 its 3p (below).
- `mtltest.m` + `mtltest.metal`: compute, render and 100 repeated renders through `MTLCreateSystemDefaultDevice()`.
- `mtltest3d.m` + `mtltest3d.metal`: small pictures with known results, a scene of 1203 draws a frame, a shader from its
  source; once for each build of it (`/var/tmp/sweetmtl3d.log`).
- `m2vtest.c`: the bridge's self-test runner, after ios-flame's `phone/metal2/m2vtest.c` (MIT), using PanVK
  (`/usr/local/lib/libvulkan_panfrost.dylib`) and logging to `/var/tmp/sweetm2v.log`.

Built by `.github/workflows/metal2.yml`: the bridge on Linux (about ten minutes, kept for as long as it does not change), the
Objective-C++ and the shaders on a Mac.

## metal52 (2026-12-24): a draw's indices, measured by the processor

On Mali's Job Manager the vertices of a draw are laid out before it, so the driver must know the smallest and the largest index. PanVK asks
the GPU: every `vkCmdDrawIndexed` becomes a compute job that looks through the whole bound buffer, a second one that writes the answer into
the draw's own jobs, and only then the vertices. mtltest3d's scene (1,203 draws a frame) spent 105.7 ms of GPU a frame that way (fetch 97).
PanVK's patch 3p lets the processor look where the bytes are there already; it cannot know that by itself, so the Metal side tells it:

- each buffer made with memory of its own (`newBufferWithLength:`, `newBufferWithBytes:`; no no-copy ones, no heaps) by its Vulkan address;
- each command buffer that may write one, from the call that says so until it is over: blits and fills into it, a compute encoder's
  buffers, `useResource:` for writing, what a render encoder binds beside a pipeline whose functions store to memory, visibility results.
  A buffer with a texture over it counts as written always. A buffer that is being written is measured by the GPU as before.
- Metal lets a program write a Shared buffer until it commits. So a buffer made without its bytes begins on the GPU's way and leaves it once
  its indices were found the same at the submission as at the draw; one draw in 16 is compared again, and a buffer found written after its
  draw goes the GPU's way for good. What the processor measured is copied, and the GPU draws from the copy: a late write can give a wrong
  picture once, never a vertex outside its memory.
- A Private buffer is measured once and remembered until something writes it.

Read: "draws' indices so far" in `/var/tmp/sweetmtl3d.log`; the line "I indices:" of the journal. Bench (a make-believe Mali-G52 under
Mesa's no-op kernel, the scene through the bridge): 72,000 of 72,000 draws by the processor, a vertex and a tiler job each instead of six;
the recording costs the same. Off: SWEET_HOST_INDICES=0 in `/var/sweet/panvk.env`.

## metal53 (2026-12-25): Core Image

Core Image makes a library of a graph of its functions ("stitching") and asks for it by an SPI, `newLibraryWithDescriptorSPI:error:`, which
Metal's base class turns into `newLibraryWithStitchedDescriptor:destinationBinaryArchive:error:`. The driver answered only the public call, so
Metal's own code read a C++ object our functions do not have, and the process ended (Messages, mtltest3d's second process). All of them are
answered now. For an app's own kernels (`CIKernel kernelsWithMetalString:`, a `.ci.metallib`) Core Image also asks what a function takes and
returns: Metal's own library class, given the same bytes, says it. The compiler gets the arguments Core Image adds to a source.

Read: the last three lines "end of ... process" in `/var/tmp/sweetmtl3d.log`; a crash there lists its callers.
