# Metal for iOS 27 on the G05

`mali-metal` of [Scion-Project/scion-kernel](https://github.com/Scion-Project/scion-kernel) (MIT): a Metal driver straight
over Mesa's Panfrost libraries, without metal2vulkan and PanVK. Written there for the Galaxy S9's Mali-G72 (Bifrost v6);
`scion-v7.patch` makes it the G05's (Mali-G52 r1, Bifrost v7), and `drm/` puts it on this port's SweetMali instead of DRM.

    scion.sh OUT                          the pinned tree with the patch
    OUT/mali-metal/tools/mesa-host.sh     Mesa and its host build (the tests need it)
    make -C OUT/mali-metal test           the driver's checks: every job chain through Mesa's pandecode, no GPU
    ../../air/linux/sdk.sh SDK            the headers for iOS on Linux
    mesa-ios.sh OUT SDK MESA              Mesa's libraries for iOS
    mali-dylib.sh OUT SDK MESA BIN        libmali_metal.dylib, mmtest, mmcheck
    frontend-mac.sh OUT STAGE             the Objective-C side (needs a Mac: workflow metal27.yml)
    install.sh ROOT STAGE BIN/libmali_metal.dylib

- `mmcheck` runs the driver's own tests (`mmtest`) on the GPU under **either** iOS: they need the kernel's SweetMali only.
- In QEMU there is no GPU: boot-arg `sweetmali=4` starts the accelerator's service alone, and `drm/sweet.mmdrm.c` then makes
  up a G52 whose jobs all end at once with nothing drawn. The system compiles its shaders and sends its frames; the screen
  stays black. What a program asks for and does not get is in `/private/var/local/mtl2.log` ("refused").
- Files in `/private/var/local` change it on the phone: see the head of `install.sh`.
- The panel (720x1604) is smaller than what iOS 27 draws for (828x1844 or 750x1670: boot-args sweetfb_w, sweetfb_h). A command buffer of the window server that draws a
  surface the display shows gets one pass more: that surface through a linear filter into one of the panel's own frames,
  which the kernel then shows without a copy (`native-metal/src/queue/display.c`, `mali-metal/src/panel.c`; the kernel's
  sysctls `sweetmali.fbshadow` and `.fbscanout`). `MM_PANEL=0` turns it off: the kernel scales with the processor then.
- Not there: tile shaders and imageblocks, SIMD-group functions, function pointer tables, mesh shaders, ray tracing. The
  bicubic filter is read as linear, 2 samples a pixel as 4.
- The first time a shader is asked for it is compiled, on the thread that draws. Two answers: the front end follows what an
  initializer writes into a constant (Core Animation keeps some 60 function constants in one), so that the branches they rule
  out are never translated (543 ms to 28 for one of its shaders on a computer), and keeps parsed modules (28 to 8); and
  `cache.sh` makes the shaders of many runs beforehand, for a driver known by its UUID (`MM_PIPELINES_BUILD`), also in the
  colour formats those runs did not have (`journal-cross.py`).
- The shaders' cache and the journals (`m2v-cache`) are made from Apple's libraries: never in git or CI.
