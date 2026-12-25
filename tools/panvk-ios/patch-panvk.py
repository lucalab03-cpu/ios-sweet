#!/usr/bin/env python3
"""Patches an unpacked Mesa 26.2.7 so PanVK (Mesa's Vulkan driver for Mali) runs on iOS over the SweetMali service.
usage: patch-panvk.py MESA_DIR SHIM_DIR      (SHIM_DIR = tools/panvk-ios/sweet-drm)

Everything is under the `sweet-ios` option (-DSWEET_IOS), so the same tree also builds the native tools
(mesa_clc, vtn_bindgen2, panfrost_compile) unchanged. Every anchor is asserted: a Mesa that differs stops here."""
import os, re, shutil, subprocess, sys

mesa, shim = sys.argv[1], sys.argv[2]

def rd(p):
    with open(os.path.join(mesa, p)) as f:
        return f.read()

def wr(p, s):
    with open(os.path.join(mesa, p), 'w') as f:
        f.write(s)

def sub_once(path, old, new):
    s = rd(path)
    if s.count(old) != 1:
        sys.exit("patch-panvk: %s: anchor found %d times, expected 1:\n%s" % (path, s.count(old), old))
    wr(path, s.replace(old, new))

# 1. The shim goes in the tree as src/sweet-drm; `dep_libdrm` becomes it. Its sys/ holds the Linux headers
#    panfrost_kmod.c and PanVK include (eventfd, timerfd, sysmacros), as stubs.
dst = os.path.join(mesa, 'src/sweet-drm')
shutil.rmtree(dst, ignore_errors=True)
shutil.copytree(shim, dst)
with open(os.path.join(dst, 'meson.build'), 'w') as f:
    f.write("""libsweetdrm = static_library(
  'sweetdrm', 'sweet.drm.c',
  include_directories : [inc_include],
  c_args : ['-Wno-deprecated-declarations'],
  gnu_symbol_visibility : 'hidden',
)
dep_libdrm = declare_dependency(
  include_directories : include_directories('.'),
  link_with : libsweetdrm,
  link_args : ['-framework', 'IOKit'],
)
""")

mo = rd('meson.options')
wr('meson.options', "option('sweet-ios', type : 'boolean', value : false,\n"
   "  description : 'PanVK on iOS through the SweetMali service')\n" + mo)

# The top level has no libdrm on Darwin (dep_libdrm = null_dep). The shim's dependency replaces it at the start
# of src/meson.build, before util, the Vulkan runtime, WSI and panfrost look at it. HAVE_LIBDRM=1 makes
# util/libdrm.h, u_sync_provider.h and WSI take the real libdrm paths, which the shim provides.
sub_once('meson.build',
"""  # We should prevent libdrm from being available when the target doesn't have it to avoid transitive
  # dependencies (such as vk-runtime) linking to it
  dep_libdrm = null_dep
endif
""",
"""  # We should prevent libdrm from being available when the target doesn't have it to avoid transitive
  # dependencies (such as vk-runtime) linking to it
  dep_libdrm = null_dep
endif
sweet_ios = host_machine.system() == 'darwin' and get_option('sweet-ios')
if sweet_ios
  add_project_arguments('-DSWEET_IOS', '-DHAVE_LIBDRM=1', language : ['c', 'cpp'])
endif
""")

s = rd('src/meson.build')
m = re.search(r"^subdir\('util'\)\n", s, re.M)
assert m, "src/meson.build: no subdir('util')"
s = s[:m.start()] + "if sweet_ios\n  subdir('sweet-drm')\nendif\n" + s[m.start():]
wr('src/meson.build', s)

# 2. Mappings of the device become the service's client memory (the shim decides per call; everything that is
#    not the device stays plain mmap/munmap).
sub_once('src/util/os_mman.h', "#if DETECT_OS_ANDROID && !defined(__LP64__)\n",
"""#if defined(SWEET_IOS)
void *sweet_os_mmap(void *address, size_t size, int prot, int flags, int fd, long long offset);
int sweet_os_munmap(void *address, size_t size);
#  define os_mmap(addr, length, prot, flags, fd, offset) \\
             sweet_os_mmap(addr, length, prot, flags, fd, offset)
#  define os_munmap(addr, length) \\
             sweet_os_munmap(addr, length)

#elif DETECT_OS_ANDROID && !defined(__LP64__)
""")

# 3. CTR_EL0 cannot be read at EL0 on Darwin (SIGILL; ios-flame hit it with Turnip). The lamu's Cortex-A75/A55
#    have 64-byte lines: DminLine = IminLine = 4, CWG = ERG = 4.
sub_once('src/util/cache_ops_aarch64.c',
r'''   __asm("mrs\t%x0, ctr_el0" : "=r"(ctr_el0));
''',
r'''#ifdef SWEET_IOS
   ctr_el0 = 0x84448004;
#else
   __asm("mrs\t%x0, ctr_el0" : "=r"(ctr_el0));
#endif
''')

# 3b. Darwin has no sched_setscheduler (the perf-counter thread, never started here): POSIX's per-thread call.
sub_once('src/panfrost/lib/kmod/panfrost_kmod.c',
"   int ret = sched_setscheduler(0, SCHED_FIFO, &rt_params);\n",
"""#ifdef SWEET_IOS
   int ret = pthread_setschedparam(pthread_self(), SCHED_FIFO, &rt_params);
#else
   int ret = sched_setscheduler(0, SCHED_FIFO, &rt_params);
#endif
""")

# 3c. vk_image has drm_format_mod (VK_EXT_image_drm_format_modifier) only on Linux/BSD; PanVK uses it everywhere.
for path, want in (('src/vulkan/runtime/vk_image.h', 1), ('src/vulkan/runtime/vk_image.c', 3)):
    s = rd(path)
    old = "#if DETECT_OS_LINUX || DETECT_OS_BSD\n"
    if s.count(old) != want:
        sys.exit("patch-panvk: %s: %d Linux/BSD gates, expected %d" % (path, s.count(old), want))
    wr(path, s.replace(old, "#if DETECT_OS_LINUX || DETECT_OS_BSD || defined(SWEET_IOS)\n"))

# 3d. The generated entrypoint tables refer to every possible panvk_* function as a weak symbol. ELF resolves the
#     missing ones to NULL at link time; Apple's ld refuses them unless they are looked up at load time, which is
#     what Mesa's own macOS driver does (src/kosmickrisp/vulkan/meson.build). panvk-ios.yml lists every symbol
#     left to load time that is not an entrypoint.
sub_once('src/panfrost/vulkan/meson.build',
"  link_args : [vulkan_icd_link_args, ld_args_bsymbolic, ld_args_gc_sections, ld_args_build_id],\n",
"  link_args : [vulkan_icd_link_args, ld_args_bsymbolic, ld_args_gc_sections, ld_args_build_id,\n"
"               sweet_ios ? ['-Wl,-undefined,dynamic_lookup'] : []],\n")

# 3e. On Apple the build-id is the Mach-O LC_UUID, 16 bytes; PanVK wants a 20-byte SHA-1 and refused to make an
#     instance (vktest, boot 2026-11-14: vkCreateInstance -> INITIALIZATION_FAILED). Mesa's macOS driver takes
#     VK_UUID_SIZE (kk_instance.c). PanVK uses at most VK_UUID_SIZE of it afterwards (driverUUID,
#     optimalTilingLayoutUUID; the cache key hashes the zero-padded buffer).
sub_once('src/panfrost/vulkan/panvk_instance.c',
"   if (build_id_len < BUILD_ID_EXPECTED_HASH_LENGTH) {\n",
"#ifdef SWEET_IOS\n   if (build_id_len < VK_UUID_SIZE) {\n#else\n   if (build_id_len < BUILD_ID_EXPECTED_HASH_LENGTH) {\n#endif\n")

# 3f. VK_EXT_external_memory_host (phase 4: the Metal runtime imports IOSurfaces and no-copy buffers as host memory;
#     m2vtest's import step failed without it, boot 2026-11-14). The kernel wires the caller's pages (SweetMali
#     IMPORT_HOST, patch 0128); the shim hands the buffer to PanVK's own dma-buf import as a descriptor that stands
#     for it (sweet_drm_import_host), so the rest of PanVK is unchanged. Mapping such memory gives back the caller's
#     pointer, and unmapping or freeing it never unmaps the caller's pages. 16 KB alignment: iOS's page.
sub_once('src/panfrost/lib/kmod/pan_kmod.c',
"      size_t size = lseek(fd, 0, SEEK_END);\n",
"""#ifdef SWEET_IOS
      size_t size = (size_t)sweet_drm_fd_size(fd);
      if (size == 0)
         size = lseek(fd, 0, SEEK_END);
#else
      size_t size = lseek(fd, 0, SEEK_END);
#endif
""")

s = rd('src/panfrost/vulkan/panvk_device_memory.c')
i = s.index('#include')
s = s[:i] + ("#ifdef SWEET_IOS\n#include <stdint.h>\nint sweet_drm_import_host(void *address, uint64_t size);\nvoid sweet_drm_forget_fd(int fd);\n#endif\n") + s[i:]
wr('src/panfrost/vulkan/panvk_device_memory.c', s)
sub_once('src/panfrost/vulkan/panvk_device_memory.c',
"   if (fd_info) {\n      assert(\n",
"""#ifdef SWEET_IOS
   if (mem->vk.host_ptr) {
      int host_fd = sweet_drm_import_host(mem->vk.host_ptr, pAllocateInfo->allocationSize);
      if (host_fd < 0) {
         result = panvk_errorf(device, VK_ERROR_INVALID_EXTERNAL_HANDLE, "host pointer %p (%" PRIu64 " bytes) not imported",
                               mem->vk.host_ptr, (uint64_t)pAllocateInfo->allocationSize);
         goto err_destroy_mem;
      }
      mem->bo = pan_kmod_bo_import(device->kmod.dev, host_fd);
      sweet_drm_forget_fd(host_fd);
      if (!mem->bo) {
         result = panvk_error(device, VK_ERROR_INVALID_EXTERNAL_HANDLE);
         goto err_destroy_mem;
      }
   } else
#endif
   if (fd_info) {
      assert(
""")
sub_once('src/panfrost/vulkan/panvk_device_memory.c',
"   void *host_addr = NULL;\n   int map_flags = MAP_SHARED;\n",
"""#ifdef SWEET_IOS
   /* imported host memory: it is the caller's own mapping */
   if (mem->vk.host_ptr) {
      mem->addr.host = mem->vk.host_ptr;
      *ppData = (char *)mem->vk.host_ptr + offset;
      return VK_SUCCESS;
   }
#endif
   void *host_addr = NULL;
   int map_flags = MAP_SHARED;
""")
sub_once('src/panfrost/vulkan/panvk_device_memory.c',
"   if (pMemoryUnmapInfo->flags & VK_MEMORY_UNMAP_RESERVE_BIT_EXT) {\n",
"""#ifdef SWEET_IOS
   if (mem->vk.host_ptr) {
      mem->addr.host = NULL;
      return VK_SUCCESS;
   }
#endif
   if (pMemoryUnmapInfo->flags & VK_MEMORY_UNMAP_RESERVE_BIT_EXT) {
""")
sub_once('src/panfrost/vulkan/panvk_device_memory.c',
"   if (mem->addr.host) {\n      ASSERTED int ret = os_munmap(mem->addr.host, pan_kmod_bo_size(mem->bo));\n      assert(!ret);\n   }\n",
"""#ifdef SWEET_IOS
   if (mem->vk.host_ptr)
      mem->addr.host = NULL; /* the caller's pages: never unmapped here */
#endif
   if (mem->addr.host) {
      ASSERTED int ret = os_munmap(mem->addr.host, pan_kmod_bo_size(mem->bo));
      assert(!ret);
   }
""")
s = rd('src/panfrost/vulkan/panvk_device_memory.c')
s += """
#ifdef SWEET_IOS
/* VK_EXT_external_memory_host: any memory type can take host pages (all of ours are host-visible). */
VKAPI_ATTR VkResult VKAPI_CALL
panvk_GetMemoryHostPointerPropertiesEXT(VkDevice _device, VkExternalMemoryHandleTypeFlagBits handleType,
                                        const void *pHostPointer,
                                        VkMemoryHostPointerPropertiesEXT *pMemoryHostPointerProperties)
{
   VK_FROM_HANDLE(panvk_device, device, _device);
   struct panvk_physical_device *physical_device = to_panvk_physical_device(device->vk.physical);

   if (handleType != VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT ||
       ((uintptr_t)pHostPointer & (16384 - 1)) != 0)
      return panvk_error(device, VK_ERROR_INVALID_EXTERNAL_HANDLE);
   uint32_t bits = 0;
   for (uint32_t i = 0; i < physical_device->memory.type_count; i++) {
      if (physical_device->memory.types[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
         bits |= 1u << i;
   }
   pMemoryHostPointerProperties->memoryTypeBits = bits;
   return VK_SUCCESS;
}
#endif
"""
wr('src/panfrost/vulkan/panvk_device_memory.c', s)

sub_once('src/panfrost/vulkan/panvk_vX_physical_device.c',
"      .EXT_external_memory_dma_buf = true,\n",
"      .EXT_external_memory_dma_buf = true,\n#ifdef SWEET_IOS\n      .EXT_external_memory_host = true,\n#endif\n")
sub_once('src/panfrost/vulkan/panvk_vX_physical_device.c',
"      .minMemoryMapAlignment = os_page_size,\n",
"      .minMemoryMapAlignment = os_page_size,\n#ifdef SWEET_IOS\n      .minImportedHostPointerAlignment = 16384,\n#endif\n")

sub_once('src/panfrost/vulkan/panvk_physical_device.c',
"""   const VkExternalMemoryHandleTypeFlags supported_handle_types =
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT |
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

   /* From the Vulkan 1.3.298 spec:
""",
"""#ifdef SWEET_IOS
   if (pExternalBufferInfo->handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT) {
      pExternalBufferProperties->externalMemoryProperties = (VkExternalMemoryProperties){
         .externalMemoryFeatures = VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT,
         .exportFromImportedHandleTypes = 0,
         .compatibleHandleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
      };
      return;
   }
#endif
   const VkExternalMemoryHandleTypeFlags supported_handle_types =
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT |
      VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;

   /* From the Vulkan 1.3.298 spec:
""")
sub_once('src/panfrost/vulkan/panvk_physical_device.c',
"""   VkExternalMemoryProperties *external_properties)
{
   const VkExternalMemoryHandleTypeFlags supported_handle_types =
""",
"""   VkExternalMemoryProperties *external_properties)
{
#ifdef SWEET_IOS
   /* linear 2D images over imported host pages (the runtime's textures over IOSurfaces) */
   if (handleType == VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT) {
      if (pImageFormatInfo->type != VK_IMAGE_TYPE_2D || pImageFormatInfo->tiling != VK_IMAGE_TILING_LINEAR)
         return panvk_errorf(physical_device, VK_ERROR_FORMAT_NOT_SUPPORTED,
                             "host memory: linear 2D images only");
      *external_properties = (VkExternalMemoryProperties){
         .externalMemoryFeatures = VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT,
         .compatibleHandleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
      };
      return VK_SUCCESS;
   }
#endif
   const VkExternalMemoryHandleTypeFlags supported_handle_types =
""")

# 3g. Framebuffer fetch (rasterization-order attachment access) on Bifrost v7 too: metal2vulkan needs it for
#     QuartzCore's path_blit (m2vtest, 2026-11-14). PanVK enables it only for v10+, whose CSF path emits its own
#     ordering; on v7's job manager the tile buffer is read in primitive order per pixel by the hardware.
#     SWEET_NO_FBFETCH=1 in the environment turns it off again. mtltest checks a framebuffer-fetch draw.
for old in ("      .EXT_rasterization_order_attachment_access = PAN_ARCH >= 10,\n",
            "      .ARM_rasterization_order_attachment_access = PAN_ARCH >= 10,\n"):
    name = old.strip().split(' ')[0]
    sub_once('src/panfrost/vulkan/panvk_vX_physical_device.c', old,
             "#ifdef SWEET_IOS\n      %s = PAN_ARCH >= 10 || (PAN_ARCH >= 7 && !getenv(\"SWEET_NO_FBFETCH\")),\n#else\n%s#endif\n" % (name, old))
s = rd('src/panfrost/vulkan/panvk_vX_physical_device.c')
old = "      .rasterizationOrderColorAttachmentAccess = PAN_ARCH >= 10,\n"
if s.count(old) != 1:
    sys.exit("patch-panvk: rasterizationOrderColorAttachmentAccess anchor")
wr('src/panfrost/vulkan/panvk_vX_physical_device.c', s.replace(old,
   "#ifdef SWEET_IOS\n      .rasterizationOrderColorAttachmentAccess = PAN_ARCH >= 10 || (PAN_ARCH >= 7 && !getenv(\"SWEET_NO_FBFETCH\")),\n#else\n" + old + "#endif\n"))

# 3h. Where PanVK's job batches come from (2026-11-25: 2 chains for a one-pass commit, 24-63 for those of 4-11
#     passes, about half a chain more per draw): every closed batch is counted by its caller and the caller's
#     caller, with whether it has a fragment job and vertex/tiler jobs (sweet.drm.c: sweet_drm_note_batch; the
#     Metal driver prints the busiest sites in its telemetry's Y rows, as offsets in this image).
sub_once('src/panfrost/vulkan/jm/panvk_vX_cmd_buffer.c',
"""   struct panvk_batch *batch = cmdbuf->cur_batch;

   if (!batch)
      return;

   assert(batch);
""",
"""   struct panvk_batch *batch = cmdbuf->cur_batch;

   if (!batch)
      return;

#ifdef SWEET_IOS
   {
      extern void sweet_drm_note_batch(void *a0, void *a1, int frag, int vtc);
      sweet_drm_note_batch(__builtin_return_address(0), __builtin_return_address(1),
                           batch->fb.desc.gpu != 0, batch->vtc_jc.first_job != 0);
   }
#endif
   assert(batch);
""")

# 3i. metal2 (2026-12-01): a linear image asks for 64-byte alignment of its memory, not 4096. metal2vulkan makes a
#     texture over a buffer (CoreAnimation's images in MTLBuffers) a linear image bound to the buffer's memory only
#     where the texels' offset in that memory is a multiple of the image's alignment (linear_plan::aliases); 4096 put
#     every texture not at the start of a page in a shadow image, copied in before each use (metal1: 4978 copies,
#     ~10 a queue submission, the GPU saturated). Mali reads and writes a linear surface from any 64-byte boundary:
#     planes' offsets are 64-aligned (pan_image_slice_align) and the rows 64 apart (pan_linear_or_tiled_row_align_req,
#     v7+). Optimal (tiled, AFBC) and sparse images keep their alignment. SWEET_IMAGE_ALIGN4K=1: 4096 again.
sub_once('src/panfrost/vulkan/panvk_image.c',
"""   const uint64_t alignment =
      image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT
         ? panvk_image_get_sparse_binding_granularity(image)
         : 4096;
""",
"""#ifdef SWEET_IOS
   const uint64_t alignment =
      image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT
         ? panvk_image_get_sparse_binding_granularity(image)
         : (image->vk.tiling == VK_IMAGE_TILING_LINEAR && !is_disjoint(image) &&
            !getenv("SWEET_IMAGE_ALIGN4K")) ? 64 : 4096;
#else
   const uint64_t alignment =
      image->vk.create_flags & VK_IMAGE_CREATE_SPARSE_BINDING_BIT
         ? panvk_image_get_sparse_binding_granularity(image)
         : 4096;
#endif
""")

# 3j. metal3 (2026-12-01): every pass with a framebuffer, one line in the shim's pass log (sweet.drm.c,
#     sweet_drm_note_pass): its chains' first jobs (what the kernel's slow-chain lines, patch 0174, name), the
#     framebuffer and render area, tile size, vertex/tiler jobs, colour targets and the first one's format, load
#     and store, and whether it is a spill (a pass split in batches). metal2: ~1.76 ms of GPU a chain, and PanVK
#     already skips untouched tiles (INTERSECT preloads, clean tiles not written back), so which passes cost it.
sub_once('src/panfrost/vulkan/jm/panvk_vX_cmd_buffer.c',
"""      /* We've now done the load.  Everything from now on should spill */
""",
"""#ifdef SWEET_IOS
      {
         extern void sweet_drm_note_pass(uint64_t vtc, uint64_t frag, unsigned jobs, unsigned w, unsigned h,
                                         unsigned aw, unsigned ah, unsigned tile, unsigned rts, unsigned fmt0,
                                         int load0, int store0, int spill, unsigned layers);
         const struct pan_fb_layout *l = &render->fb.layout;

         sweet_drm_note_pass(batch->vtc_jc.first_job, batch->frag_jc.first_job, batch->vtc_jc.job_index,
                             l->width_px, l->height_px,
                             (unsigned)(l->render_area_px.max_x - l->render_area_px.min_x + 1),
                             (unsigned)(l->render_area_px.max_y - l->render_area_px.min_y + 1),
                             l->tile_size_px, l->rt_count, (unsigned)l->rt_formats[0],
                             (int)fbd_info.load->rts[0].in_bounds_load, (int)fbd_info.store->rts[0].store,
                             fbd_info.load == &render->fb.spill.load, enabled_layer_count);
      }
#endif
      /* We've now done the load.  Everything from now on should spill */
""")

# 3k. metal7 (2026-12-02): shaderFloat16 on Bifrost v7 with SWEET_FP16=1 (SweetMTLDriver's abtest phase "fp16"). PanVK
#     offers it only on v10+; Bifrost has fp16 arithmetic (two lanes a register), and metal2vulkan then answers
#     supportsNativeHardwareFP16 and keeps Metal's half types instead of widening them to float.
sub_once('src/panfrost/vulkan/panvk_vX_physical_device.c',
"""      .shaderFloat16 = PAN_ARCH >= 10,
""",
"""#ifdef SWEET_IOS
      .shaderFloat16 = PAN_ARCH >= 10 || (PAN_ARCH >= 7 && getenv("SWEET_FP16")),
#else
      .shaderFloat16 = PAN_ARCH >= 10,
#endif
""")

# 3l. metal7: every image's layout to the shim's image log (sweet.drm.c, sweet_drm_note_image): AFBC or not, and why
#     not (usage STORAGE / HOST_TRANSFER, MUTABLE_FORMAT on v7, linear tiling).
sub_once('src/panfrost/vulkan/panvk_image.c',
"""   image->vk.drm_format_mod = panvk_image_get_mod(image, pCreateInfo);
""",
"""   image->vk.drm_format_mod = panvk_image_get_mod(image, pCreateInfo);
#ifdef SWEET_IOS
   {
      extern void sweet_drm_note_image(unsigned w, unsigned h, unsigned fmt, unsigned tiling, unsigned usage,
                                       unsigned flags, uint64_t mod);
      sweet_drm_note_image(image->vk.extent.width, image->vk.extent.height, (unsigned)image->vk.format,
                           (unsigned)image->vk.tiling, (unsigned)image->vk.usage, (unsigned)image->vk.create_flags,
                           image->vk.drm_format_mod);
   }
#endif
""")

# 3m. (2026-12-24) A draw's descriptors are put in the Bifrost tables by the CPU as it is recorded, where PanVK runs a
#     compute job for each stage of each draw (desc_copy): up to two more jobs a draw, which its vertex job waits
#     for. The CPU has the descriptors anyway: a push set's lie in the command buffer's own memory, and a set that is
#     not UPDATE_AFTER_BIND may not change once it is bound. The compute job stays for shaders with storage images
#     (their table is made otherwise), for UPDATE_AFTER_BIND sets (read as the GPU runs) and for more than 48
#     descriptors. SWEET_GPU_DESC=1: PanVK's own way. SWEET_BENCH: the same on a computer, for trying it there.
sub_once('src/panfrost/vulkan/panvk_shader.h',
"""      struct panvk_priv_mem map;
      uint32_t count[PANVK_BIFROST_DESC_TABLE_COUNT];
   } others;
""",
"""      struct panvk_priv_mem map;
      uint32_t count[PANVK_BIFROST_DESC_TABLE_COUNT];
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      /* map as the CPU reads it at each draw; host_count 0: it has none, or more than fit */
      uint32_t host_count;
      uint32_t host[48];
#endif
   } others;
""")
sub_once('src/panfrost/vulkan/panvk_cmd_desc_state.h',
"""   uint64_t img_attrib_table;
   uint64_t dyn_ssbos;
""",
"""   uint64_t img_attrib_table;
   uint64_t dyn_ssbos;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   bool filled; /* the tables hold their descriptors already */
#endif
""")
sub_once('src/panfrost/vulkan/panvk_vX_nir_lower_descriptors.c',
"""   desc_info->used_set_mask = lower_info->used_set_mask;
}
""",
"""#if PAN_ARCH < 9 && (defined(SWEET_IOS) || defined(SWEET_BENCH))
   desc_info->others.host_count = copy_count <= ARRAY_SIZE(desc_info->others.host) ? copy_count : 0;
   if (desc_info->others.host_count)
      memcpy(desc_info->others.host, lower_info->others[0].map, copy_count * sizeof(uint32_t));
#endif
   desc_info->used_set_mask = lower_info->used_set_mask;
}
""")
sub_once('src/panfrost/vulkan/panvk_vX_shader.c',
"""         blob_copy_bytes(blob, copy_table, others_count * sizeof(*copy_table));
      }
   }
""",
"""         blob_copy_bytes(blob, copy_table, others_count * sizeof(*copy_table));
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
         if (others_count <= ARRAY_SIZE(shader->desc_info.others.host)) {
            shader->desc_info.others.host_count = others_count;
            memcpy(shader->desc_info.others.host, copy_table, others_count * sizeof(*copy_table));
         }
#endif
      }
   }
""")
sub_once('src/panfrost/vulkan/panvk_vX_cmd_desc_state.c',
"""VkResult
panvk_per_arch(cmd_prepare_shader_desc_tables)(
""",
"""#if defined(SWEET_IOS) || defined(SWEET_BENCH)
/* What bifrost/panvk_vX_meta_desc_copy.c's shader does, on the CPU; false: that shader has to. */
static bool
fill_tables(const struct panvk_descriptor_state *desc_state, const struct panvk_shader_desc_info *desc_info,
            uint8_t *const tables[PANVK_BIFROST_DESC_TABLE_COUNT])
{
   static int gpu = -1;
   if (gpu < 0)
      gpu = getenv("SWEET_GPU_DESC") != NULL;
   if (gpu || !desc_info->others.host_count || desc_info->others.count[PANVK_BIFROST_DESC_TABLE_IMG])
      return false;

   const uint8_t *sets[16] = {0};
   uint32_t counts[16] = {0};
   for (uint32_t i = 0; i < desc_info->others.host_count; i++) {
      const uint32_t s = COPY_DESC_HANDLE_EXTRACT_TABLE(desc_info->others.host[i]);
      if (sets[s])
         continue;
      const struct panvk_descriptor_set *set = s < MAX_SETS ? desc_state->sets[s] : NULL;
      if (!set || !set->descs.host ||
          (set != desc_state->push_sets[s] &&
           (!set->layout ||
            (set->layout->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT))))
         return false;
      sets[s] = set->descs.host;
      counts[s] = set->desc_count;
   }

   const uint32_t *handle = desc_info->others.host;
   for (uint32_t t = 0; t < PANVK_BIFROST_DESC_TABLE_COUNT; t++) {
      const size_t size = t == PANVK_BIFROST_DESC_TABLE_UBO ? 8 : PANVK_DESCRIPTOR_SIZE;
      for (uint32_t i = 0; i < desc_info->others.count[t]; i++, handle++) {
         const uint32_t s = COPY_DESC_HANDLE_EXTRACT_TABLE(*handle);
         const uint32_t from = COPY_DESC_HANDLE_EXTRACT_INDEX(*handle);
         if (from < counts[s])
            memcpy(tables[t] + i * size, sets[s] + (size_t)from * PANVK_DESCRIPTOR_SIZE, size);
         else
            memset(tables[t] + i * size, 0, size);
      }
   }
   return true;
}
#endif

VkResult
panvk_per_arch(cmd_prepare_shader_desc_tables)(
""")
sub_once('src/panfrost/vulkan/panvk_vX_cmd_desc_state.c',
"""   struct panvk_shader_desc_state *shader_desc_state)
{
   for (uint32_t i = 0; i < ARRAY_SIZE(desc_info->others.count); i++) {
""",
"""   struct panvk_shader_desc_state *shader_desc_state)
{
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   uint8_t *cpu_tables[PANVK_BIFROST_DESC_TABLE_COUNT] = {0};
#endif
   for (uint32_t i = 0; i < ARRAY_SIZE(desc_info->others.count); i++) {
""")
sub_once('src/panfrost/vulkan/panvk_vX_cmd_desc_state.c',
"""      shader_desc_state->tables[i] = ptr.gpu;

""",
"""      shader_desc_state->tables[i] = ptr.gpu;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      cpu_tables[i] = ptr.cpu;
#endif

""")
sub_once('src/panfrost/vulkan/panvk_vX_cmd_desc_state.c',
"""   uint32_t tex_count =
      desc_info->others.count[PANVK_BIFROST_DESC_TABLE_TEXTURE];
""",
"""#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   shader_desc_state->filled = fill_tables(desc_state, desc_info, cpu_tables);
#endif

   uint32_t tex_count =
      desc_info->others.count[PANVK_BIFROST_DESC_TABLE_TEXTURE];
""")
sub_once('src/panfrost/vulkan/bifrost/panvk_vX_meta_desc_copy.c',
"""   uint64_t copy_table = panvk_priv_mem_dev_addr(desc_info->others.map);
   if (!copy_table)
      return VK_SUCCESS;
""",
"""   uint64_t copy_table = panvk_priv_mem_dev_addr(desc_info->others.map);
   if (!copy_table)
      return VK_SUCCESS;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   if (shader_desc_state->filled)
      return VK_SUCCESS;
#endif
""")

# 3n. (2026-12-24) Descriptors updated after they are bound, and arrays only partly filled, on Bifrost v7:
#     metal2vulkan puts every live texture and sampler in such arrays for argument buffers (mtltest3d, 24/12: "an
#     argument buffer"). PanVK's own comment has it: "In theory, update-after-bind is supported on bifrost, but the
#     descriptor limits would be too low for the descriptorIndexing feature" (which stays off). The compute job above
#     reads the sets as the GPU runs, and copies an element nobody reads as it lies. The limits are PanVK's own per
#     stage. SWEET_NO_UAB=1 takes it back.
s = rd('src/panfrost/vulkan/panvk_vX_physical_device.c')
uab = "(PAN_ARCH >= 9 || (PAN_ARCH >= 7 && !getenv(\"SWEET_NO_UAB\")))"
n = 0
for name in ('descriptorBindingSampledImageUpdateAfterBind', 'descriptorBindingStorageImageUpdateAfterBind',
             'descriptorBindingStorageBufferUpdateAfterBind', 'descriptorBindingUniformTexelBufferUpdateAfterBind',
             'descriptorBindingStorageTexelBufferUpdateAfterBind', 'descriptorBindingUpdateUnusedWhilePending',
             'descriptorBindingPartiallyBound'):
    old = "      .%s = PAN_ARCH >= 9,\n" % name
    if s.count(old) != 1:
        sys.exit("patch-panvk: %s anchor" % name)
    s = s.replace(old, "      .%s = SWEET_UAB,\n" % name)
for name in ('Samplers', 'UniformBuffers', 'StorageBuffers', 'SampledImages', 'StorageImages', 'InputAttachments',
             'UniformBuffersDynamic', 'StorageBuffersDynamic'):
    for scope in ('maxPerStageDescriptor', 'maxDescriptorSet'):
        old = "      .%sUpdateAfterBind%s =\n         PAN_ARCH >= 9 ?" % (scope, name)
        if s.count(old) != 1:
            if scope == 'maxPerStageDescriptor' and name.endswith('Dynamic'):
                continue
            sys.exit("patch-panvk: %sUpdateAfterBind%s anchor" % (scope, name))
        s = s.replace(old, "      .%sUpdateAfterBind%s =\n         SWEET_UAB ?" % (scope, name))
old = "      .maxPerStageUpdateAfterBindResources =\n         PAN_ARCH >= 9 ?"
if s.count(old) != 1:
    sys.exit("patch-panvk: maxPerStageUpdateAfterBindResources anchor")
s = s.replace(old, "      .maxPerStageUpdateAfterBindResources =\n         SWEET_UAB ?")
s = s.replace("maxUpdateAfterBindDescriptorsInAllPools =\n         PAN_ARCH >= 9 ?", "maxUpdateAfterBindDescriptorsInAllPools =\n         SWEET_UAB ?")
s = s.replace("maxUpdateAfterBindDescriptorsInAllPools = PAN_ARCH >= 9 ?", "maxUpdateAfterBindDescriptorsInAllPools = SWEET_UAB ?")
i = s.index('\nvoid\npanvk_per_arch(get_physical_device_extensions)')
s = s[:i] + ("\n#if defined(SWEET_IOS) || defined(SWEET_BENCH)\n#define SWEET_UAB %s\n#else\n#define SWEET_UAB (PAN_ARCH >= 9)\n#endif\n" % uab) + s[i:]
wr('src/panfrost/vulkan/panvk_vX_physical_device.c', s)

# 3o. (2026-12-24) Linear images over host pages at the caller's row pitch (VK_EXT_image_drm_format_modifier, an
#     explicit layout). CoreAnimation's surfaces have rows 128 bytes apart (750 pixels: 3072), PanVK's own linear
#     images 64 (3008), so each app's screen was a shadow, copied in and out on every frame (metal14, 4/12; again
#     "lays rows 3008 bytes apart" on 24/12). metal2vulkan asks for such an image, and PanVK refused it for host
#     allocations alone. SWEET_NO_HOSTPITCH=1 takes it back.
s = rd('src/panfrost/vulkan/panvk_physical_device.c')
old = "      if (pImageFormatInfo->type != VK_IMAGE_TYPE_2D || pImageFormatInfo->tiling != VK_IMAGE_TILING_LINEAR)\n"
if s.count(old) != 1:
    sys.exit("patch-panvk: host memory tiling anchor")
s = s.replace(old, """      const VkPhysicalDeviceImageDrmFormatModifierInfoEXT *mod =
         vk_find_struct_const(pImageFormatInfo->pNext, PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT);
      const bool pitched = pImageFormatInfo->tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT && mod &&
                           mod->drmFormatModifier == DRM_FORMAT_MOD_LINEAR && !getenv("SWEET_NO_HOSTPITCH");
      if (pImageFormatInfo->type != VK_IMAGE_TYPE_2D ||
          (pImageFormatInfo->tiling != VK_IMAGE_TILING_LINEAR && !pitched))
""")
wr('src/panfrost/vulkan/panvk_physical_device.c', s)
sub_once('src/panfrost/vulkan/panvk_image.c',
"         : (image->vk.tiling == VK_IMAGE_TILING_LINEAR && !is_disjoint(image) &&\n",
"""         : ((image->vk.tiling == VK_IMAGE_TILING_LINEAR ||
             (image->vk.tiling == VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT &&
              image->vk.drm_format_mod == DRM_FORMAT_MOD_LINEAR)) && !is_disjoint(image) &&
""")

# 3p. (2026-12-24) Indexed draws without the GPU's detour. On Job Manager GPUs PanVK turns each vkCmdDrawIndexed into an
#     indirect draw: a write-value job, a compute job that looks for the smallest and the largest index, a second one
#     that writes them into the draw's own jobs, one after the other. mtltest3d's scene (1,203 draws a frame) spent
#     105 ms of GPU a frame on them (fetch 97, 24/12). Three things:
#     - The search ran over the whole bound buffer (metal2vulkan binds its 128 MB blocks: 65,536 threads for a draw of
#       six indices) and not over the draw's indices. Now as many workgroups as the draw needs.
#     - Where the bytes are already there, the CPU looks, and the draw goes as vkCmdDraw's does. PanVK cannot know
#       that a chain still running, or one not yet sent, writes them: the Metal side says which buffers are the program's
#       own and which the GPU may be writing (sweet_panvk_buffer, sweet_panvk_buffer_writes). Any other address
#       (metal2vulkan's own buffers) keeps the detour. The indices of a buffer the CPU may still write are copied into
#       the command buffer, so what the GPU reads is what was measured; a Private buffer's are measured once.
#       Metal lets the program write a Shared buffer until it commits: a buffer's draws take the detour until its bytes
#       were found the same as the work went to the GPU as when the draw was recorded, one draw in 16 is looked at again
#       after that, and a buffer found written late takes the detour from then on (counted: sweet_panvk_index_counts).
#       SWEET_HOST_INDICES=N: the longest list the CPU copies (4096; 0: the detour for all).
#     - A draw of no indices, its count in a buffer, left the search without a result: smallest 0xffff, largest 0, a
#       range of 4 billion vertices written past the varyings' memory, a GPU hang of 2 s and a reset (fetch 97:
#       metal2vulkan draws each indexed indirect draw twice, one of the two with no indices). Mesa 26.3.2 still has it.
sub_once('src/panfrost/libpan/draw_helper.cl',
"""   const uint32_t vertex_range = max_vertex - min_vertex + 1;
""",
"""   /* sweet-ios 3p: no index at all, or only restarts, leaves the smallest above the largest: nothing to draw */
   const uint32_t vertex_range =
      index_count != 0 && min_vertex <= max_vertex ? max_vertex - min_vertex + 1 : 0;
""")
sub_once('src/panfrost/vulkan/panvk_buffer.h',
"""struct panvk_buffer {
   struct vk_buffer vk;
};
""",
"""struct panvk_device_memory;

struct panvk_buffer {
   struct vk_buffer vk;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   struct panvk_device_memory *mem; /* what it is bound to, and where */
   uint64_t mem_offset;
#endif
};

#if defined(SWEET_IOS) || defined(SWEET_BENCH)
/* 3p: what the Metal side told of the bytes at `address` */
enum panvk_sweet_bytes {
   PANVK_SWEET_UNKNOWN, /* nothing, or the GPU may be writing them */
   PANVK_SWEET_UNPROVEN, /* the program's, not seen yet to be written before the draws and not after */
   PANVK_SWEET_SHARED,  /* the program's, which its CPU may write at any time */
   PANVK_SWEET_PRIVATE, /* the program's, which only the GPU writes, and it does not now: `version` until it does */
};
/* `check`: look at this draw's bytes again as its command buffer is submitted */
enum panvk_sweet_bytes panvk_sweet_bytes_at(uint64_t address, uint64_t size, uint64_t *version, bool *check);
/* A draw's submission: whether its bytes were written since its recording, and are not to be trusted any more */
void panvk_sweet_bytes_checked(uint64_t address, bool late);
/* A draw's indices went by the CPU (0), by its memory of a Private buffer (1), by the GPU (2) */
void panvk_sweet_count_indices(unsigned how);

/* A draw to look at again (panvk_sweet_check_indices) */
struct panvk_sweet_check {
   uint64_t address, version;
   const uint8_t *from;
   void *copy; /* NULL: a Private buffer's, drawn in place */
   uint32_t count, size, lo, hi;
   bool restart, drawn; /* drawn: from the copy */
};
#endif
""")
sub_once('src/panfrost/vulkan/panvk_buffer.c',
"""      buffer->vk.device_address = mem->addr.dev + pBindInfos[i].memoryOffset;
""",
"""      buffer->vk.device_address = mem->addr.dev + pBindInfos[i].memoryOffset;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      buffer->mem = mem;
      buffer->mem_offset = pBindInfos[i].memoryOffset;
#endif
""")
s = rd('src/panfrost/vulkan/panvk_buffer.c')
s += """
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
/*
 * 3p. The program's Metal buffers by address (patch-panvk.py). The Metal side names each as it makes it and as it lets it
 * go, and says when a command buffer that may write it was encoded and when that one was over; it holds the buffer until
 * then, so no address is given again while a write is owed.
 */
#include "util/rb_tree.h"
#include "util/simple_mtx.h"

struct sweet_buffer {
   struct rb_node node;
   uint64_t start, end;
   bool private_storage;
   bool proven;      /* a draw's indices were there as it was recorded */
   bool late;        /* or were not: the GPU measures it */
   uint32_t writers; /* command buffers that may write it, not over yet */
   uint32_t draws;
   uint64_t version; /* another after each writer */
};

static simple_mtx_t sweet_buffers_lock = SIMPLE_MTX_INITIALIZER; /* held for a search of the tree, no more */
static struct rb_tree sweet_buffers = {0};
static uint64_t sweet_versions;
static uint64_t sweet_index_counts[4];

static int
sweet_buffer_cmp(const struct rb_node *a, const struct rb_node *b)
{
   const struct sweet_buffer *x = rb_node_data(struct sweet_buffer, a, node);
   const struct sweet_buffer *y = rb_node_data(struct sweet_buffer, b, node);
   return x->start < y->start ? 1 : x->start > y->start ? -1 : 0;
}

static int
sweet_buffer_holds(const struct rb_node *n, const void *key)
{
   const struct sweet_buffer *b = rb_node_data(struct sweet_buffer, n, node);
   const uint64_t at = *(const uint64_t *)key;
   return at < b->start ? -1 : at >= b->end ? 1 : 0;
}

void *sweet_panvk_buffer(uint64_t address, uint64_t size, bool private_storage, bool filled);
void sweet_panvk_buffer_gone(void *buffer);
void sweet_panvk_buffer_writes(void *buffer, bool begins);
void sweet_panvk_index_counts(uint64_t counts[4]);

/* `filled`: made with its bytes. NULL where the range is empty or meets another's (memory two buffers share: neither says the
 * whole of it) */
PUBLIC void *
sweet_panvk_buffer(uint64_t address, uint64_t size, bool private_storage, bool filled)
{
   struct sweet_buffer *b = address && size ? calloc(1, sizeof(*b)) : NULL;
   if (!b)
      return NULL;
   b->start = address;
   b->end = address + size;
   b->private_storage = private_storage;
   b->proven = private_storage || filled;
   b->version = p_atomic_inc_return(&sweet_versions);
   simple_mtx_lock(&sweet_buffers_lock);
   const uint64_t last = b->end - 1;
   bool free_range = !rb_tree_search(&sweet_buffers, &b->start, sweet_buffer_holds) &&
                     !rb_tree_search(&sweet_buffers, &last, sweet_buffer_holds);
   if (free_range)
      rb_tree_insert(&sweet_buffers, &b->node, sweet_buffer_cmp);
   simple_mtx_unlock(&sweet_buffers_lock);
   if (!free_range) {
      free(b);
      return NULL;
   }
   return b;
}

PUBLIC void
sweet_panvk_buffer_gone(void *buffer)
{
   struct sweet_buffer *b = buffer;
   if (!b)
      return;
   simple_mtx_lock(&sweet_buffers_lock);
   rb_tree_remove(&sweet_buffers, &b->node);
   simple_mtx_unlock(&sweet_buffers_lock);
   free(b);
}

/* A command buffer that may write it was encoded (`begins`), or is over: done, refused or dropped */
PUBLIC void
sweet_panvk_buffer_writes(void *buffer, bool begins)
{
   struct sweet_buffer *b = buffer;
   if (!b)
      return;
   if (begins) {
      p_atomic_inc(&b->writers);
   } else {
      p_atomic_set(&b->version, p_atomic_inc_return(&sweet_versions));
      p_atomic_dec(&b->writers);
   }
}

/* Draws whose indices the CPU measured, those it had measured before, those the GPU did, and buffers written late, since the
 * process began */
PUBLIC void
sweet_panvk_index_counts(uint64_t counts[4])
{
   for (unsigned i = 0; i < 4; i++)
      counts[i] = p_atomic_read(&sweet_index_counts[i]);
}

void
panvk_sweet_count_indices(unsigned how)
{
   p_atomic_inc(&sweet_index_counts[how]);
}

void
panvk_sweet_bytes_checked(uint64_t address, bool late)
{
   simple_mtx_lock(&sweet_buffers_lock);
   struct rb_node *n = rb_tree_search(&sweet_buffers, &address, sweet_buffer_holds);
   if (n) {
      struct sweet_buffer *b = rb_node_data(struct sweet_buffer, n, node);
      if (late && !b->late)
         p_atomic_inc(&sweet_index_counts[3]);
      b->late |= late;
      b->proven = true;
   }
   simple_mtx_unlock(&sweet_buffers_lock);
}

enum panvk_sweet_bytes
panvk_sweet_bytes_at(uint64_t address, uint64_t size, uint64_t *version, bool *check)
{
#ifdef SWEET_BENCH
   const char *all = getenv("SWEET_ALL_INDICES");
   if (all) {
      *version = 1;
      *check = false;
      return *all == 'p' ? PANVK_SWEET_PRIVATE : PANVK_SWEET_SHARED;
   }
#endif
   enum panvk_sweet_bytes answer = PANVK_SWEET_UNKNOWN;
   simple_mtx_lock(&sweet_buffers_lock);
   struct rb_node *n = rb_tree_search(&sweet_buffers, &address, sweet_buffer_holds);
   if (n) {
      struct sweet_buffer *b = rb_node_data(struct sweet_buffer, n, node);
      if (size <= b->end - address && !b->late && p_atomic_read(&b->writers) == 0) {
         *version = p_atomic_read(&b->version);
         *check = b->draws < 8 || b->draws % 16 == 0;
         b->draws++;
         answer = b->private_storage ? PANVK_SWEET_PRIVATE : b->proven ? PANVK_SWEET_SHARED : PANVK_SWEET_UNPROVEN;
      }
   }
   simple_mtx_unlock(&sweet_buffers_lock);
   return answer;
}
#endif
"""
wr('src/panfrost/vulkan/panvk_buffer.c', s)
sub_once('src/panfrost/vulkan/panvk_device_memory.h',
"""   struct {
      uint64_t dev;
      void *host;
   } addr;

""",
"""   struct {
      uint64_t dev;
      void *host;
   } addr;

#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   void *peek; /* 3p: this driver's own mapping, made where the program has none */
#endif

""")
sub_once('src/panfrost/vulkan/panvk_device_memory.h',
"""                               VK_OBJECT_TYPE_DEVICE_MEMORY)
""",
"""                               VK_OBJECT_TYPE_DEVICE_MEMORY)

#if defined(SWEET_IOS) || defined(SWEET_BENCH)
/* 3p: its bytes as the CPU reads them, NULL for memory imported or not mappable. With `gpu_wrote`, bytes the GPU may have
 * written: NULL where the CPU's caches could still hold older ones. */
const uint8_t *panvk_sweet_peek(struct panvk_device_memory *mem, bool gpu_wrote);
#endif
""")
sub_once('src/panfrost/vulkan/panvk_device_memory.c',
"""      mem->addr.host = NULL; /* the caller's pages: never unmapped here */
#endif
""",
"""      mem->addr.host = NULL; /* the caller's pages: never unmapped here */
#endif
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   if (mem->peek)
      os_munmap(mem->peek, pan_kmod_bo_size(mem->bo));
#endif
""")
s = rd('src/panfrost/vulkan/panvk_device_memory.c')
s += """
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
const uint8_t *
panvk_sweet_peek(struct panvk_device_memory *mem, bool gpu_wrote)
{
   if (!mem || mem->vk.host_ptr || (mem->bo->flags & PAN_KMOD_BO_FLAG_NO_MMAP) ||
       (gpu_wrote && (mem->bo->flags & PAN_KMOD_BO_FLAG_WB_MMAP)))
      return NULL;

   void *at = p_atomic_read(&mem->peek);
   if (at)
      return at;
   /* metal2vulkan keeps a block mapped for its whole life */
   at = p_atomic_read(&mem->addr.host);
   if (at)
      return at;
   at = pan_kmod_bo_mmap(mem->bo, PROT_READ, MAP_SHARED, NULL);
   if (at == MAP_FAILED)
      return NULL;
   void *before = p_atomic_cmpxchg_ptr(&mem->peek, NULL, at);
   if (before) {
      os_munmap(at, pan_kmod_bo_size(mem->bo));
      return before;
   }
   return at;
}
#endif
"""
wr('src/panfrost/vulkan/panvk_device_memory.c', s)
sub_once('src/panfrost/vulkan/panvk_cmd_draw.h',
"""      uint64_t dev_addr;
      uint64_t size;
      uint8_t index_size;
   } ib;
""",
"""      uint64_t dev_addr;
      uint64_t size;
      uint8_t index_size;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      struct panvk_device_memory *mem; /* 3p: where it lies, NULL: not known */
      uint64_t mem_offset;
#endif
   } ib;
""")
sub_once('src/panfrost/vulkan/panvk_cmd_draw.h',
"""      uint32_t index_size;
      uint32_t offset;
      bool restart_enable;
   } index;
""",
"""      uint32_t index_size;
      uint32_t offset;
      bool restart_enable;
      bool measured; /* sweet-ios 3p: vertex.raw_offset and the draw's vertex range are known already */
   } index;
""")
sub_once('src/panfrost/vulkan/panvk_vX_cmd_draw.c',
"""      cmdbuf->state.gfx.ib.dev_addr = panvk_buffer_gpu_ptr(buf, offset);
   } else {
      cmdbuf->state.gfx.ib.size = 0;
""",
"""      cmdbuf->state.gfx.ib.dev_addr = panvk_buffer_gpu_ptr(buf, offset);
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      cmdbuf->state.gfx.ib.mem = buf->mem;
      cmdbuf->state.gfx.ib.mem_offset = buf->mem_offset + offset;
#endif
   } else {
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      cmdbuf->state.gfx.ib.mem = NULL;
#endif
      cmdbuf->state.gfx.ib.size = 0;
""")
sub_once('src/panfrost/vulkan/jm/panvk_cmd_buffer.h',
"""   struct list_head push_sets;
   struct panvk_batch *cur_batch;
""",
"""   struct list_head push_sets;
   struct panvk_batch *cur_batch;
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   struct util_dynarray sweet_checks; /* 3p: struct panvk_sweet_check */
#endif
""")
jmcb = 'src/panfrost/vulkan/jm/panvk_vX_cmd_buffer.c'
sub_once(jmcb,
"""   panvk_cmd_buffer_obj_list_reset(cmdbuf, push_sets);
""",
"""   panvk_cmd_buffer_obj_list_reset(cmdbuf, push_sets);
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   util_dynarray_clear(&cmdbuf->sweet_checks);
#endif
""")
sub_once(jmcb,
"""   panvk_cmd_buffer_obj_list_cleanup(cmdbuf, push_sets);
""",
"""   panvk_cmd_buffer_obj_list_cleanup(cmdbuf, push_sets);
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   util_dynarray_fini(&cmdbuf->sweet_checks);
#endif
""")
sub_once(jmcb,
"""   list_inithead(&cmdbuf->batches);
   *cmdbuf_out = &cmdbuf->vk;
""",
"""   list_inithead(&cmdbuf->batches);
#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   util_dynarray_init(&cmdbuf->sweet_checks, NULL);
#endif
   *cmdbuf_out = &cmdbuf->vk;
""")
sub_once('src/panfrost/vulkan/jm/panvk_cmd_buffer.h',
"""void panvk_per_arch(cmd_close_batch)(struct panvk_cmd_buffer *cmdbuf);
""",
"""void panvk_per_arch(cmd_close_batch)(struct panvk_cmd_buffer *cmdbuf);

#if defined(SWEET_IOS) || defined(SWEET_BENCH)
/* 3p: as the command buffer goes to the GPU */
void panvk_per_arch(sweet_check_indices)(struct panvk_cmd_buffer *cmdbuf);
#endif
""")
sub_once('src/panfrost/vulkan/jm/panvk_vX_gpu_queue.c',
"""         container_of(submit->command_buffers[j], struct panvk_cmd_buffer, vk);

""",
"""         container_of(submit->command_buffers[j], struct panvk_cmd_buffer, vk);

#if defined(SWEET_IOS) || defined(SWEET_BENCH)
      panvk_per_arch(sweet_check_indices)(cmdbuf);
#endif
""")
jm = 'src/panfrost/vulkan/jm/panvk_vX_cmd_draw.c'
sub_once(jm,
"""#include "panvk_cmd_draw.h"
""",
"""#include "panvk_cmd_draw.h"
#include "panvk_device_memory.h"
""")
sub_once(jm,
"""   return draw->info.indirect.buffer_dev_addr != 0 ||
          draw->info.index.index_size != 0;
""",
"""   return draw->info.indirect.buffer_dev_addr != 0 ||
          (draw->info.index.index_size != 0 && !draw->info.index.measured);
""")
sub_once(jm,
"""      cfg.index_count = is_indirect_draw(draw) ? 1 : draw->info.vertex.count;
""",
"""      cfg.index_count = is_indirect_draw(draw) ? 1 : draw->info.vertex.count;
      if (draw->info.index.measured) {
         /* as panlib_patch_draw_tiler_dcd does it */
         cfg.indices = draw->info.index.buffer_dev_addr;
         cfg.base_vertex_offset =
            (int64_t)draw->info.vertex.base - draw->info.vertex.raw_offset;
      }
""")
sub_once(jm,
"""VKAPI_ATTR void VKAPI_CALL
panvk_per_arch(CmdDrawIndexed)(VkCommandBuffer commandBuffer,
""",
"""#if defined(SWEET_IOS) || defined(SWEET_BENCH)
#define SWEET_MEASURE(name, type, none)                                        \\
   /* the smallest and the largest of `n` indices, copied to `to` where there is one */ \\
   static void name(const type *restrict from, type *restrict to, uint32_t n,  \\
                    bool restart, uint32_t *lo, uint32_t *hi)                  \\
   {                                                                           \\
      type min = none, max = 0;                                                \\
      if (to && restart) {                                                     \\
         for (uint32_t i = 0; i < n; i++) {                                    \\
            const type v = from[i], h = v == none ? 0 : v;                     \\
            min = MIN2(min, v);                                                \\
            max = MAX2(max, h);                                                \\
            to[i] = v;                                                         \\
         }                                                                     \\
      } else if (to) {                                                         \\
         for (uint32_t i = 0; i < n; i++) {                                    \\
            const type v = from[i];                                            \\
            min = MIN2(min, v);                                                \\
            max = MAX2(max, v);                                                \\
            to[i] = v;                                                         \\
         }                                                                     \\
      } else {                                                                 \\
         for (uint32_t i = 0; i < n; i++) {                                    \\
            const type v = from[i], h = restart && v == none ? 0 : v;          \\
            min = MIN2(min, v);                                                \\
            max = MAX2(max, h);                                                \\
         }                                                                     \\
      }                                                                        \\
      *lo = min;                                                               \\
      *hi = max;                                                               \\
   }
SWEET_MEASURE(sweet_measure8, uint8_t, UINT8_MAX)
SWEET_MEASURE(sweet_measure16, uint16_t, UINT16_MAX)
SWEET_MEASURE(sweet_measure32, uint32_t, UINT32_MAX)

static void
sweet_measure(const uint8_t *from, void *to, uint32_t n, uint32_t size, bool restart, uint32_t *lo, uint32_t *hi)
{
   if (size == 4)
      sweet_measure32((const uint32_t *)from, to, n, restart, lo, hi);
   else if (size == 2)
      sweet_measure16((const uint16_t *)from, to, n, restart, lo, hi);
   else
      sweet_measure8(from, to, n, restart, lo, hi);
}

/* What the lists of Private buffers measured: the same mesh is drawn on every frame */
struct sweet_measure {
   uint64_t address, version;
   uint32_t count, kind, lo, hi;
};
static struct {
   simple_mtx_t lock;
   struct sweet_measure kept[1024];
} sweet_measures = {.lock = SIMPLE_MTX_INITIALIZER};

void
panvk_per_arch(sweet_check_indices)(struct panvk_cmd_buffer *cmdbuf)
{
   util_dynarray_foreach(&cmdbuf->sweet_checks, struct panvk_sweet_check, c) {
      if (!c->copy) {
         uint64_t version = c->version;
         bool again;
         if (panvk_sweet_bytes_at(c->address, 1, &version, &again) == PANVK_SWEET_PRIVATE && version != c->version)
            panvk_sweet_bytes_checked(c->address, true);
         continue;
      }
      const bool late = memcmp(c->from, c->copy, (size_t)c->count * c->size) != 0;
      panvk_sweet_bytes_checked(c->address, late);
      if (late && c->drawn) {
         /* this draw's vertices are laid out already: the new indices, where they stay among them */
         uint32_t lo, hi;
         sweet_measure(c->from, NULL, c->count, c->size, c->restart, &lo, &hi);
         if (lo >= c->lo && hi <= c->hi)
            memcpy(c->copy, c->from, (size_t)c->count * c->size);
      }
   }
   util_dynarray_clear(&cmdbuf->sweet_checks);
}

/* 3p (patch-panvk.py): the draw with the CPU's smallest and largest index. False: the GPU has to find them. */
static bool
draw_indexed_measured(struct panvk_cmd_buffer *cmdbuf, uint32_t indexCount, uint32_t instanceCount, uint32_t firstIndex,
                      int32_t vertexOffset, uint32_t firstInstance)
{
   static int limit = -1;
   if (limit < 0) {
      const char *said = getenv("SWEET_HOST_INDICES");
      limit = said ? atoi(said) : 4096;
   }
   const uint32_t size = cmdbuf->state.gfx.ib.index_size;
   const uint64_t at = (uint64_t)firstIndex * size, bytes = (uint64_t)indexCount * size;
   if (limit <= 0 || !size || !cmdbuf->state.gfx.ib.mem || indexCount > (1u << 22) || at + bytes > cmdbuf->state.gfx.ib.size)
      return false;

   uint64_t version = 0, address = cmdbuf->state.gfx.ib.dev_addr + at;
   bool check = false;
   const enum panvk_sweet_bytes bytes_are = panvk_sweet_bytes_at(address, bytes, &version, &check);
   if (bytes_are == PANVK_SWEET_UNKNOWN || (bytes_are != PANVK_SWEET_PRIVATE && indexCount > limit) ||
       (bytes_are == PANVK_SWEET_UNPROVEN && !check))
      return false;
   const uint8_t *from = panvk_sweet_peek(cmdbuf->state.gfx.ib.mem, bytes_are == PANVK_SWEET_PRIVATE);
   if (!from)
      return false;
   from += cmdbuf->state.gfx.ib.mem_offset + at;

   const bool restart = cmdbuf->vk.dynamic_graphics_state.ia.primitive_restart_enable;
   struct panvk_sweet_check again = {
      .address = address, .version = version, .from = from, .count = indexCount, .size = size, .restart = restart,
   };
   uint32_t lo, hi;
   if (bytes_are != PANVK_SWEET_PRIVATE) {
      struct pan_ptr copy = panvk_cmd_alloc_dev_mem(cmdbuf, desc, bytes, 64);
      if (!copy.gpu)
         return false;
      sweet_measure(from, copy.cpu, indexCount, size, restart, &lo, &hi);
      again.copy = copy.cpu;
      again.drawn = bytes_are == PANVK_SWEET_SHARED;
      if (!again.drawn) {
         util_dynarray_append(&cmdbuf->sweet_checks, again);
         return false;
      }
      address = copy.gpu;
      panvk_sweet_count_indices(0);
   } else {
      const uint32_t kind = size << 1 | restart;
      const uint32_t slot = ((address >> 1) * 0x9e3779b97f4a7c15ull ^ (uint64_t)indexCount * 0xff51afd7ed558ccdull) >> 54;
      simple_mtx_lock(&sweet_measures.lock);
      struct sweet_measure k = sweet_measures.kept[slot];
      simple_mtx_unlock(&sweet_measures.lock);
      const bool known = k.address == address && k.version == version && k.count == indexCount && k.kind == kind;
      if (known) {
         lo = k.lo;
         hi = k.hi;
      } else {
         sweet_measure(from, NULL, indexCount, size, restart, &lo, &hi);
         k.address = address;
         k.version = version;
         k.count = indexCount;
         k.kind = kind;
         k.lo = lo;
         k.hi = hi;
         simple_mtx_lock(&sweet_measures.lock);
         sweet_measures.kept[slot] = k;
         simple_mtx_unlock(&sweet_measures.lock);
      }
      panvk_sweet_count_indices(known);
   }
   again.lo = lo;
   again.hi = hi;
   if (check)
      util_dynarray_append(&cmdbuf->sweet_checks, again);
   if (lo > hi)
      return true; /* only restarts */

   struct panvk_draw_data draw = {
      .info = {
         .index = panvk_draw_info_index(cmdbuf, 0),
         .vertex.base = vertexOffset,
         .vertex.raw_offset = (int32_t)(lo + (uint32_t)vertexOffset),
         .vertex.count = indexCount,
         .instance.base = firstInstance,
         .instance.count = instanceCount,
         .prim = panvk_get_client_prim(cmdbuf),
      },
      .vertex_range = hi - lo + 1,
      .padded_vertex_count = padded_vertex_count(cmdbuf, hi - lo + 1, instanceCount),
   };
   draw.info.index.buffer_dev_addr = address;
   draw.info.index.measured = true;
   panvk_cmd_draw(cmdbuf, &draw);
   return true;
}
#endif

VKAPI_ATTR void VKAPI_CALL
panvk_per_arch(CmdDrawIndexed)(VkCommandBuffer commandBuffer,
""")
sub_once(jm,
"""   struct pan_ptr indirect_index_alloc = panvk_cmd_alloc_dev_mem(
      cmdbuf, desc, sizeof(struct VkDrawIndexedIndirectCommand), 8);
""",
"""#if defined(SWEET_IOS) || defined(SWEET_BENCH)
   if (draw_indexed_measured(cmdbuf, indexCount, instanceCount, firstIndex, vertexOffset, firstInstance))
      return;
   panvk_sweet_count_indices(2);
#endif

   struct pan_ptr indirect_index_alloc = panvk_cmd_alloc_dev_mem(
      cmdbuf, desc, sizeof(struct VkDrawIndexedIndirectCommand), 8);
""")
s = rd(jm)
old = """         .indirect.stride = 0,
         .prim = panvk_get_client_prim(cmdbuf),
      },
   };

   panvk_cmd_draw_indirect(cmdbuf, &draw);
"""
if s.count(old) != 1:
    sys.exit("patch-panvk: CmdDrawIndexed's draw anchor")
s = s.replace(old, """         .indirect.stride = 0,
         .prim = panvk_get_client_prim(cmdbuf),
      },
   };
   /* sweet-ios 3p: the search for the smallest and the largest index takes its size from here: this draw's, not all of
    * the bound buffer */
   draw.info.index.buffer_size = (uint64_t)indexCount * draw.info.index.index_size;

   panvk_cmd_draw_indirect(cmdbuf, &draw);
""")
wr(jm, s)

# (iOS's linker has no list of what may be seen, a computer's build for the benches has this one)
sub_once('src/vulkan/vulkan.sym',
"""		vk_icdNegotiateLoaderICDInterfaceVersion;
""",
"""		vk_icdNegotiateLoaderICDInterfaceVersion;
		sweet_panvk_*;
""")

# 3s. (2026-12-24) Data that steps by instances, in a draw whose first vertex is not 0. The hardware numbers the vertices
#     through all instances, divides that number by the buffer's divisor and adds the draw's first vertex (offset_start: the
#     first vertex, or the smallest index and what is added to each) only then: right for data by vertex, but instance n of
#     a draw from vertex 100 reads element n + 100. Gallium's panfrost takes it off again ("per-instance data needs to be
#     offset in response to a delayed start", emit_vertex_attribute in pan_cmdstream.c); PanVK never did, 26.3.2 included.
#     Also the stride: the one bound with the buffer, where the pipeline leaves it to that.
s = rd(jm)
for a, b in ((
"""                       const struct panvk_attrib_buf *buf,
                       struct mali_attribute_packed *desc,
                       struct libpan_draw_helper_attrib_info *helper_attrib_info)
{
""",
"""                       uint32_t stride, const struct panvk_attrib_buf *buf,
                       struct mali_attribute_packed *desc,
                       struct libpan_draw_helper_attrib_info *helper_attrib_info)
{
"""), (
"""         helper_attrib_info->stride = per_instance ? buf_info->stride : 0;
""",
"""         helper_attrib_info->stride = per_instance ? stride : 0;
         /* sweet-ios 3s */
         helper_attrib_info->first_stride = per_instance && buf_info->divisor ? stride : 0;
"""), (
"""            cfg.offset += draw->info.instance.base * buf_info->stride;
""",
"""            cfg.offset += draw->info.instance.base * stride;
         /* sweet-ios 3s: the hardware adds the first vertex after the division by the divisor: not wanted here */
         if (per_instance && buf_info->divisor && draw->info.instance.count > 1)
            cfg.offset -= draw->info.vertex.raw_offset * (int32_t)stride;
"""), (
"""                                &vi->bindings[buf_idx],
                                &cmdbuf->state.gfx.vb.bufs[buf_idx],
                                &attrib_descs[i], helper_attrib_info);
""",
"""                                &vi->bindings[buf_idx],
                                dyns->vi_binding_strides[buf_idx],
                                &cmdbuf->state.gfx.vb.bufs[buf_idx],
                                &attrib_descs[i], helper_attrib_info);
""")):
    assert s.count(a) == 1, "3s: " + a
    s = s.replace(a, b)
wr(jm, s)
sub_once('src/panfrost/libpan/draw_helper.h',
"""    /* When the attribute is per instance, the stride otherwise 0 */
    uint32_t stride;
""",
"""    /* When the attribute is per instance, the stride otherwise 0 */
    uint32_t stride;

    /* sweet-ios 3s: the same, and 0 too where all instances share one element */
    uint32_t first_stride;
""")
sub_once('src/panfrost/libpan/draw_helper.cl',
"""      cfg.offset = info.base_offset + draw->instance.base * info.stride;
""",
"""      cfg.offset = info.base_offset + draw->instance.base * info.stride;
      /* sweet-ios 3s */
      if (draw->instance.count > 1)
         cfg.offset -= draw->vertex.raw_offset * (int32_t)info.first_stride;
""")

# 3q, 3t. The Bifrost compiler: five cases it packs or folds wrongly (atomics, 16-bit pairs, a repeated half read as a
#     half to extend), found with iOS 27's image kernels and our own mm_half_cs. The same file is in
#     tools/ios27/metal/scion-v7.patch.
for name in ('bifrost-atomics-and-swizzles.patch',
             'bifrost-late-alu-width.patch'):   # 3r. 16-bit sources that are halves of two registers
    subprocess.run(['patch', '-s', '-p1', '--fuzz=0', '-d', mesa, '-i',
                    os.path.join(os.path.dirname(os.path.abspath(__file__)), name)], check=True)

# 4. iOS has no Vulkan loader: the driver itself exports vkGetInstanceProcAddr (the metal2vulkan bridge opens
#    the driver as its loader, as ios-flame does with Turnip).
s = rd('src/panfrost/vulkan/panvk_instance.c')
assert 'vk_icdGetInstanceProcAddr(VkInstance instance, const char *pName)' in s, "panvk_instance.c: no ICD entry point"
s += """
#ifdef SWEET_IOS
PUBLIC VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetInstanceProcAddr(VkInstance instance, const char *pName)
{
   return panvk_GetInstanceProcAddr(instance, pName);
}
#endif
"""
wr('src/panfrost/vulkan/panvk_instance.c', s)

print("patch-panvk: ok")
