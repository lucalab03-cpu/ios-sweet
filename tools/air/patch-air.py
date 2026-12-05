#!/usr/bin/env python3
"""air (ios-sweet): HakiOS-MTK's Metal driver on our kernel (tools/air/README.md).

  patch-air.py mesa   MESA-TREE HK-CHECKOUT AIR-DIR     after tools/mesa-ios/patch-mesa.py, on Mesa 25.0.7
  patch-air.py plugin HK-CHECKOUT OUT-DIR AIR-DIR       their plug-in's sources, made ours, into OUT-DIR

HK-CHECKOUT is github.com/oosexgang/xnu-kernel-mtk-helio at the pin in air-ios.yml (MIT). AIR-DIR is tools/air.
Every edit names the text it expects and stops the build when that text is not there exactly once.
"""
import os
import re
import shutil
import subprocess
import sys


def rd(p):
    with open(p, encoding='utf-8') as f:
        return f.read()


def wr(p, s):
    with open(p, 'w', encoding='utf-8') as f:
        f.write(s)


def sub_once(path, old, new):
    s = rd(path)
    if s.count(old) != 1:
        sys.exit("patch-air: %s: anchor found %d times, expected 1:\n%s" % (path, s.count(old), old))
    wr(path, s.replace(old, new))


def sub_all(path, old, new, least):
    s = rd(path)
    n = s.count(old)
    if n < least:
        sys.exit("patch-air: %s: %r found %d times, expected at least %d" % (path, old, n, least))
    wr(path, s.replace(old, new))
    return n


def run_patch(tree, text, what):
    r = subprocess.run(['patch', '-p1', '-N', '-s'], cwd=tree, input=text.encode(),
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        sys.exit("patch-air: %s does not apply:\n%s" % (what, r.stdout.decode(errors='replace')))


def without_files(patch_text, drop):
    """The unified diff without the sections of the files in `drop` (paths after a/ and b/)."""
    out, keep = [], True
    lines = patch_text.splitlines(keepends=True)
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith('--- ') and i + 1 < len(lines) and lines[i + 1].startswith('+++ '):
            path = lines[i + 1][4:].split('\t')[0].strip()
            path = path[2:] if path.startswith('b/') else path
            keep = path not in drop
        if keep:
            out.append(line)
        i += 1
    return ''.join(out)


def mesa(tree, hk, air):
    hk_mesa = os.path.join(hk, 'tools', 'mesa')

    # 1. the AIR frontend (their tools/mesa/air) as src/compiler/air, and the one meson line that reaches it
    dst = os.path.join(tree, 'src', 'compiler', 'air')
    shutil.rmtree(dst, ignore_errors=True)
    shutil.copytree(os.path.join(hk_mesa, 'air'), dst)
    for f in ('sweet_air_glue.h', 'sweet_air_say.c', 'sweet_air_mesa.c'):
        shutil.copy(os.path.join(air, f), os.path.join(dst, f))
    run_patch(tree, rd(os.path.join(hk_mesa, 'air-frontend.patch')), 'air-frontend.patch')

    # 2. their panfrost changes for Metal's shaders (panfrost-hakios-perf.patch): every UBO pushed, 16-bit UBO loads
    #    widened to words, small private arrays in registers instead of scratch memory, transaction elimination off
    #    (IOSurfaces change behind a resource), variant compiles counted. Its pan_job.c hunk extends their Darwin patch,
    #    which we do not take (ours is tools/mesa-ios/patch-mesa.py): the counters it would define are in sweet_air_mesa.c.
    perf = without_files(rd(os.path.join(hk_mesa, 'panfrost-hakios-perf.patch')),
                         {'src/gallium/drivers/panfrost/pan_job.c'})
    run_patch(tree, perf, 'panfrost-hakios-perf.patch (without pan_job.c)')

    # 3. libOSMesa carries the frontend and air_metal.c (their panfrost-osmesa-air.patch, written again for our
    #    meson.build). The image is installed as /usr/local/lib/libsweet-air.dylib, next to the OpenGL one.
    m = os.path.join(tree, 'src', 'gallium', 'targets', 'osmesa', 'meson.build')
    sub_once(m, "  'osmesa_target.c',\n  gnu_symbol_visibility : 'hidden',\n",
             "  ['osmesa_target.c', '../../../compiler/air/air_metal.c', '../../../compiler/air/sweet_air_mesa.c',\n"
             "   '../../../compiler/air/sweet_air_say.c'],\n  gnu_symbol_visibility : 'hidden',\n")
    # (their kernel's job-queue calls are weak: absent here, so a command buffer waits for its fence instead)
    sub_once(m, "  link_args : [ld_args_gc_sections, osmesa_link_args],\n",
             "  link_args : [ld_args_gc_sections, osmesa_link_args, '-Wl,-U,_hakios_drm_last_seq',\n"
             "               '-Wl,-U,_hakios_drm_wait_seq', '-Wl,-U,_hakios_drm_surface_seq'],\n")
    sub_once(m, "    inc_gallium_drivers,\n  ],\n",
             "    inc_gallium_drivers, inc_mapi, inc_mesa, inc_gallium_winsys_sw,\n  ],\n")
    sub_once(m, "driver_swrast, driver_panfrost, dep_libdrm, idep_mesautil,\n",
             "driver_swrast, driver_panfrost, dep_libdrm, idep_mesautil, idep_air,\n")

    # 4. air_metal.c on our kernel
    a = os.path.join(dst, 'air_metal.c')
    sub_once(a, "#include <stdarg.h>\n#include <stddef.h>\n",
             """/* ios-sweet (tools/air/patch-air.py): logs and switches (sweet_air_glue.h), the screen and the surface import */
#include <stdint.h>
#include "sweet_air_glue.h"
struct pipe_screen;
struct pipe_screen *sweet_panfrost_screen(void);
int sweet_air_surface_fd(uint32_t surface, uint64_t *size_out);
void sweet_drm_forget_fd(int fd);

#include <stdarg.h>
#include <stddef.h>
""")
    # the screen: panfrost on the SweetMali service, as libOSMesa opens it (tools/mesa-ios/osmesa/sweet_winsys.c)
    s = rd(a)
    begin = s.find("   if (!software) {\n      int fd = drmOpenWithType(\"panfrost\", NULL, DRM_NODE_RENDER);\n")
    end_mark = "      device->screen = panfrost_drm_screen_create(fd, &config);\n"
    end = s.find(end_mark, begin)
    if begin < 0 or end < 0 or s.count(end_mark) != 1:
        sys.exit("patch-air: air_metal.c: the panfrost screen block was not found as expected")
    s = s[:begin] + ("   if (!software) {\n"
                     "      /* ios-sweet: panfrost on the SweetMali service (sweet_panfrost_screen, libOSMesa's own) */\n"
                     "      device->screen = sweet_panfrost_screen();\n") + s[end + len(end_mark):]
    wr(a, s)
    # the import: the surface's pages through the shim's IMPORT_HOST, not an ID their kernel looks up
    sub_once(a, "      texture->res = device->screen->resource_from_handle(device->screen, &templ, &whandle,\n"
                "                                                          PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE);\n",
             """#ifdef SWEET_IOS
      /* ios-sweet: the surface's own pages (SweetMali IMPORT_HOST), cleaned once (sweet_air_mesa.c) */
      int sweet_fd = sweet_air_surface_fd((uint32_t)import->id, &whandle.size);
      if (sweet_fd < 0) {
         say(why, why_size, "IOSurface %d: its pages were not given to the GPU (no such surface, a base address "
                            "not on a 16 KB page, or the kernel refused the import)", import->id);
         free(texture);
         return NULL;
      }
      whandle.handle = (unsigned)sweet_fd;
#endif
      texture->res = device->screen->resource_from_handle(device->screen, &templ, &whandle,
                                                          PIPE_HANDLE_USAGE_FRAMEBUFFER_WRITE);
#ifdef SWEET_IOS
      sweet_drm_forget_fd(sweet_fd);
#endif
""")
    print("patch-air mesa: ok")


def plugin(hk, out, air):
    src = os.path.join(hk, 'userland', 'src')
    os.makedirs(out, exist_ok=True)
    names = ['hakiosmetal.m']
    shutil.copy(os.path.join(src, 'hakiosmetal.m'), os.path.join(out, 'hakiosmetal.m'))
    metal = os.path.join(out, 'metal')
    shutil.rmtree(metal, ignore_errors=True)
    shutil.copytree(os.path.join(src, 'metal'), metal)
    shutil.copy(os.path.join(hk, 'tools', 'mesa', 'air', 'air_metal.h'), os.path.join(out, 'air_metal.h'))
    for f in ('sweet_air_glue.h', 'sweet_air_say.c', 'sweet_air_log.c'):
        shutil.copy(os.path.join(air, f), os.path.join(out, f))
    # their log.cpp printed to standard output; rwm_print is sweet_air_log.c's
    os.remove(os.path.join(metal, 'log.cpp'))

    files = [os.path.join(out, 'hakiosmetal.m')] + [os.path.join(metal, f) for f in sorted(os.listdir(metal))]
    lib_refs = 0
    for p in files:
        s = rd(p)
        lib_refs += s.count('"/hakios/lib/libhakiosair.dylib"')
        s = s.replace('"/hakios/lib/libhakiosair.dylib"', '"/usr/local/lib/libsweet-air.dylib"')
        s = s.replace('"/hakios/share/', '"/usr/local/share/sweet/air/')
        wr(p, s)
    if lib_refs < 3:
        sys.exit("patch-air: the compiler library's path was found %d times (air.cpp, perf.cpp, drawable.cpp)" % lib_refs)
    for p in files:
        if '/hakios/lib/' in rd(p).replace('/hakios/lib/libhakiosair.dylib', ''):
            print("patch-air: note: %s still names /hakios/lib/ (a comment?)" % os.path.basename(p))

    # the in-place import (a texture over an IOSurface's own memory): their kernel described the surface through the
    # HakiosGPU service (kHakiosSurface 0x7e); here IOSurface's own calls describe it and the compiler library imports
    # its pages (sweet_air_mesa.c). air.args "air_inplace=0" turns it off: every surface then takes their copy roads.
    d = os.path.join(metal, 'drawable.cpp')
    sub_once(d, "#include <IOKit/IOKitLib.h>\n#include <dlfcn.h>\n",
             "#include <IOKit/IOKitLib.h>\n#include <IOSurface/IOSurfaceRef.h>\n#include <dlfcn.h>\n"
             "extern \"C\" bool rwm_boot_arg(const char *text);\n")
    s = rd(d)
    begin_mark = "\tconnection = rwd_shared_connection();\n"
    end_mark = "\tif (rwd_surface_describe(connection, id, &surface, why, why_size) != 0) {\n\t\treturn NULL;\n\t}\n"
    begin, end = s.find(begin_mark), s.find(end_mark)
    if s.count(begin_mark) != 1 or s.count(end_mark) != 1 or not 0 <= begin < end:
        sys.exit("patch-air: drawable.cpp: the describe block was not found as expected")
    s = s[:begin] + """\t/* ios-sweet: no HakiosGPU service; the surface described by IOSurface itself (tools/air/patch-air.py) */
\tconnection = 0;
\t(void)connection;
\tif (rwm_boot_arg("air_inplace=0")) {
\t\trwd_say(why, why_size, "in-place import off (air_inplace=0 in /var/sweet/air.args)");
\t\treturn NULL;
\t}
\tmemset(&surface, 0, sizeof(surface));
\tsurface.surface = id;
\tsurface.width = (uint32_t)IOSurfaceGetWidth((IOSurfaceRef)iosurface);
\tsurface.height = (uint32_t)IOSurfaceGetHeight((IOSurfaceRef)iosurface);
\tsurface.pixelFormat = (uint32_t)IOSurfaceGetPixelFormat((IOSurfaceRef)iosurface);
\tsurface.planes = (uint32_t)IOSurfaceGetPlaneCount((IOSurfaceRef)iosurface);
\tsurface.rowBytes = (uint32_t)IOSurfaceGetBytesPerRow((IOSurfaceRef)iosurface);
\tsurface.size = (uint64_t)IOSurfaceGetAllocSize((IOSurfaceRef)iosurface);
\tsurface.offset = 0;
""" + s[end + len(end_mark):]
    wr(d, s)
    # (the rest of their file stays: rwd_shared_connection and the kernel calls are no longer reached from here)

    # The Mali does not snoop the processor's caches. Their kernel kept surfaces coherent for them; ours does not (metal2
    # cleans every shared surface at commit). So at -commit: a surface the buffer READS in place (another process's layer,
    # which its CPU keeps drawing) and one it DRAWS into in place are cleaned and invalidated before the GPU touches them.
    # air.args "air_noclean=1" leaves them alone (what it costs).
    sf = os.path.join(metal, 'surfaces.cpp')
    sub_once(sf, "#include <unistd.h>\n\nextern \"C\" void\nrwm_sampled_add(",
             """#include <unistd.h>

/* ios-sweet (tools/air/patch-air.py): a surface's pages out of the processor's caches, as metal2 does at commit */
extern "C" void
sweet_air_clean_surface(IOSurfaceRef s)
{
	static int off = -1;

	if (off < 0) {
		off = rwm_boot_arg("air_noclean=1");
	}
	if (s == nullptr || off) {
		return;
	}
	const uintptr_t base = (uintptr_t)IOSurfaceGetBaseAddress(s), end = base + IOSurfaceGetAllocSize(s);

	for (uintptr_t a = base & ~(uintptr_t)63; base != 0 && a < end; a += 64) {
		__asm__ volatile("dc civac, %0" : : "r"(a) : "memory");
	}
	__asm__ volatile("dsb sy" : : : "memory");
}

/* the surfaces a buffer draws into, each once (the synchronous road never reaches rwm_works_drawn) */
extern "C" void
sweet_air_clean_drawn(struct rwm_work *const *works, unsigned count)
{
	uint32_t done[16];
	unsigned ndone = 0;

	for (unsigned n = 0; n < count; n++) {
		for (unsigned k = 0; k < works[n]->target_surface_count; k++) {
			const uint32_t id = works[n]->target_surface[k];
			unsigned j;

			for (j = 0; j < ndone && done[j] != id; j++) {
			}
			if (id == 0 || j < ndone) {
				continue;
			}
			if (ndone < 16) {
				done[ndone++] = id;
			}
			IOSurfaceRef s = IOSurfaceLookup(id);

			if (s != nullptr) {
				sweet_air_clean_surface(s);
				CFRelease(s);
			}
		}
	}
}

extern "C" void
rwm_sampled_add(""")
    sub_once(sf, "\tIOSurfaceIncrementUseCount(found);\n\ts->at[s->count++] = found;\n",
             "\tIOSurfaceIncrementUseCount(found);\n\ts->at[s->count++] = found;\n\tsweet_air_clean_surface(found);     /* ios-sweet */\n")
    cb = os.path.join(metal, 'cmdbuf.cpp')
    sub_once(cb, '#include "rwm.h"\n', '#include "rwm.h"\n\nextern "C" void sweet_air_clean_drawn(struct rwm_work *const *works, unsigned count);\n')
    sub_once(cb, "\tif (inuse_wanted()) {\n\t\trwm_works_sampled(works, count, &c->sampled);\n\t}\n",
             "\tif (inuse_wanted()) {\n\t\trwm_works_sampled(works, count, &c->sampled);\n\t}\n"
             "\tsweet_air_clean_drawn(works, count);   /* ios-sweet: the targets in place, before the GPU writes them */\n")

    # Function constants without Apple's compiler service (their src/inject.c, camtl=1): MTLFunctionConstantValues keeps
    # the values CoreAnimation sets, -newFunctionWithName:constantValues: and -newFunctionWithDescriptor:error: answer the
    # plain function with those values attached (hakiosFunctionConstants), which hakiosmetal.m hands to the compiler
    # library when it builds the pipeline. Taken verbatim into sweet_air_specialize.c; SweetMTLDriver calls
    # sweet_air_specialize() in every process it gives this driver (not with /var/sweet/air-nospecialize).
    inj = rd(os.path.join(src, 'inject.c'))
    a = inj.find("typedef struct { unsigned long location, length; } NSRangeLike;\n")
    b0 = inj.find("static void\nspecialize_without_apple(void)\n{\n")
    b = inj.find("\n}\n", b0)
    if a < 0 or b0 < a or b < 0:
        sys.exit("patch-air: inject.c: the function-constant hooks were not found as expected")
    wr(os.path.join(out, 'sweet_air_specialize.c'), '''/*
 * Generated by ios-sweet tools/air/patch-air.py from HakiOS-MTK's userland/src/inject.c (github.com/oosexgang/
 * xnu-kernel-mtk-helio, MIT): its function-constant hooks (camtl=1), unchanged, with say() writing to sweetair.log.
 */
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sweet_air_line(const char *text, size_t len);
__attribute__((visibility("default"))) void sweet_air_specialize(void);

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	char line[600];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	sweet_air_line(line, strlen(line));
}

''' + inj[a:b + 3] + '''
void sweet_air_specialize(void)
{
	static int done;

	if (!done) {
		done = 1;
		specialize_without_apple();
	}
}
''')
    print("patch-air plugin: ok (%d files, sweet_air_specialize.c from %d lines of inject.c)" % (len(files), inj[a:b + 3].count("\n")))


if __name__ == '__main__':
    if len(sys.argv) == 5 and sys.argv[1] == 'mesa':
        mesa(sys.argv[2], sys.argv[3], sys.argv[4])
    elif len(sys.argv) == 5 and sys.argv[1] == 'plugin':
        plugin(sys.argv[2], sys.argv[3], sys.argv[4])
    else:
        sys.exit(__doc__)
