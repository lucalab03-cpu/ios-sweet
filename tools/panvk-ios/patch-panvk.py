#!/usr/bin/env python3
"""Patches an unpacked Mesa 26.2.7 so PanVK (Mesa's Vulkan driver for Mali) runs on iOS over the SweetMali service.
usage: patch-panvk.py MESA_DIR SHIM_DIR      (SHIM_DIR = tools/panvk-ios/sweet-drm)

Everything is under the `sweet-ios` option (-DSWEET_IOS), so the same tree also builds the native tools
(mesa_clc, vtn_bindgen2, panfrost_compile) unchanged. Every anchor is asserted: a Mesa that differs stops here."""
import os, re, shutil, sys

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
