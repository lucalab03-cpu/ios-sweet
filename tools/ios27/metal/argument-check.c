/* The test of the front end's argument buffers inside iOS 27 (QEMU): put into SpringBoard (sweetinject=...;/usr/local/lib/argcheck.dylib,SpringBoard), it makes VFX's particle pipeline (Weather's clouds)
 * with its picture on, asks each buffer binding whether it is an argument buffer, makes the encoder as VFX does, puts a texture and a sampler in and says in /var/tmp/arg.txt where they went. 02/01/2027.
 *   cc -O2 -dynamiclib -install_name /usr/local/lib/argcheck.dylib argument-check.c -Wl,-adhoc_codesign */
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>
#include <pthread.h>
typedef void *id; typedef void *SEL;
static id (*cls)(const char *); static SEL (*sel)(const char *); static void *ms;
#define M(r, ...) ((r (*)(id, SEL, ##__VA_ARGS__))ms)
#define S(n) sel(n)
static id str(const char *s) { return M(id, const char *)(cls("NSString"), S("stringWithUTF8String:"), s); }
static const char *utf(id s) { return s ? M(const char *)(s, S("UTF8String")) : "-"; }
static FILE *o;
static void members(id st, int depth, long *tex, long *smp)
{
   id ms_ = M(id)(st, S("members")); unsigned long n = M(unsigned long)(ms_, S("count"));
   for (unsigned long i = 0; i < n; i++) {
      id m = M(id, unsigned long)(ms_, S("objectAtIndex:"), i);
      unsigned long t = M(unsigned long)(m, S("dataType")), ix = M(unsigned long)(m, S("argumentIndex")), at = M(unsigned long)(m, S("offset"));
      fprintf(o, "%*s%s type %lu index %lu offset %lu\n", depth * 2, "", utf(M(id)(m, S("name"))), t, ix, at);
      if (t == 58 && *tex < 0) *tex = (long)ix;
      if (t == 59 && *smp < 0) *smp = (long)ix;
      if (t == 1) members(M(id)(m, S("structType")), depth + 1, tex, smp);
   }
   fflush(o);
}
static void *run(void *x)
{
   (void)x; pthread_set_qos_class_self_np(0x21, 0);
   sleep(15);
   o = fopen("/var/tmp/arg.txt", "w"); if (!o) return 0;
   cls = dlsym(RTLD_DEFAULT, "objc_getClass"); sel = dlsym(RTLD_DEFAULT, "sel_registerName"); ms = dlsym(RTLD_DEFAULT, "objc_msgSend");
   id (*mk)(void) = dlsym(RTLD_DEFAULT, "MTLCreateSystemDefaultDevice"); id dev = mk ? mk() : 0; id err = 0;
   fprintf(o, "device %s\n", dev ? utf(M(id)(dev, S("name"))) : "none"); fflush(o);
   id url = M(id, id)(cls("NSURL"), S("fileURLWithPath:"), str("/System/Library/PrivateFrameworks/VFX.framework/default.metallib"));
   id lib = M(id, id, id *)(dev, S("newLibraryWithURL:error:"), url, &err);
   fprintf(o, "library %p %s\n", lib, err ? utf(M(id)(err, S("description"))) : ""); fflush(o);
   for (int lit = 0; lit < 2; lit++) {
   id fcv = M(id)(M(id)(cls("MTLFunctionConstantValues"), S("alloc")), S("init")); bool yes = true; static const unsigned char zero[64];
   for (int w = 0; w < 2; w++) { /* every constant 0, as VFX gives them all */
      id fn = M(id, id)(lib, S("newFunctionWithName:"), str(w ? "particle_quad_frag" : "particle_quad_vert"));
      id all = fn ? M(id)(M(id)(fn, S("functionConstantsDictionary")), S("allValues")) : 0; unsigned long n = all ? M(unsigned long)(all, S("count")) : 0;
      fprintf(o, "%lu constants\n", n);
      for (unsigned long i = 0; i < n; i++) {
         id c = M(id, unsigned long)(all, S("objectAtIndex:"), i);
         M(void, const void *, unsigned long, id)(fcv, S("setConstantValue:type:withName:"), zero, M(unsigned long)(c, S("type")), M(id)(c, S("name")));
      }
   }
   M(void, const void *, unsigned long, id)(fcv, S("setConstantValue:type:withName:"), &yes, 53, str("enable_texture_2d"));
   if (lit) M(void, const void *, unsigned long, id)(fcv, S("setConstantValue:type:withName:"), &yes, 53, str("has_pbr_lighting"));
   id v = M(id, id, id, id *)(lib, S("newFunctionWithName:constantValues:error:"), str("particle_quad_vert"), fcv, &err);
   id f = M(id, id, id, id *)(lib, S("newFunctionWithName:constantValues:error:"), str("particle_quad_frag"), fcv, &err);
   fprintf(o, "== lit %d functions %p %p %s\n", lit, v, f, err ? utf(M(id)(err, S("description"))) : ""); fflush(o);
   if (!v || !f) continue;
   id d = M(id)(M(id)(cls("MTLRenderPipelineDescriptor"), S("alloc")), S("init"));
   M(void, id)(d, S("setVertexFunction:"), v); M(void, id)(d, S("setFragmentFunction:"), f);
   id c0 = M(id, unsigned long)(M(id)(d, S("colorAttachments")), S("objectAtIndexedSubscript:"), 0); M(void, unsigned long)(c0, S("setPixelFormat:"), 80);
   id r = 0; err = 0;
   id p = M(id, id, unsigned long, id *, id *)(dev, S("newRenderPipelineStateWithDescriptor:options:reflection:error:"), d, 3, &r, &err);
   fprintf(o, "pipeline %p reflection %p %s\n", p, r, err ? utf(M(id)(err, S("description"))) : ""); fflush(o);
   for (int stage = 0; r && stage < 2; stage++) {
      id bs = M(id)(r, S(stage ? "fragmentBindings" : "vertexBindings")); unsigned long n = M(unsigned long)(bs, S("count"));
      for (unsigned long i = 0; i < n; i++) {
         id b = M(id, unsigned long)(bs, S("objectAtIndex:"), i); long type = M(long)(b, S("type"));
         fprintf(o, "%s binding %s type %ld index %lu", stage ? "fragment" : "vertex", utf(M(id)(b, S("name"))), type, M(unsigned long)(b, S("index")));
         if (type != 0) { fprintf(o, "\n"); continue; }
         id pt = M(id)(b, S("bufferPointerType")); bool is = pt && M(bool)(pt, S("elementIsArgumentBuffer"));
         fprintf(o, " size %lu argument buffer %d\n", M(unsigned long)(b, S("bufferDataSize")), is); fflush(o);
         if (!is) continue;
         long tex = -1, smp = -1; id st = M(id)(b, S("bufferStructType")); if (st) members(st, 1, &tex, &smp);
         id e = M(id, id)(dev, S("newArgumentEncoderWithBufferBinding:"), b); if (!e) { fprintf(o, "  NO ENCODER\n"); continue; }
         unsigned long z = M(unsigned long)(e, S("encodedLength"));
         id buf = M(id, unsigned long, unsigned long)(dev, S("newBufferWithLength:options:"), z + 64, 0); unsigned char *m = M(void *)(buf, S("contents")); memset(m, 0xee, z + 64);
         M(void, id, unsigned long)(e, S("setArgumentBuffer:offset:"), buf, 0);
         if (!strcmp(utf(M(id)(b, S("name"))), "material")) tex = 201; /* VFX has the numbers in its code: 200, 201, 230, 231 */
         if (tex >= 0) {
            id td = M(id, unsigned long, unsigned long, unsigned long, bool)(cls("MTLTextureDescriptor"), S("texture2DDescriptorWithPixelFormat:width:height:mipmapped:"), 80, 16, 16, false);
            id t = M(id, id)(dev, S("newTextureWithDescriptor:"), td); M(void, id, unsigned long)(e, S("setTexture:atIndex:"), t, (unsigned long)tex);
         }
         if (smp >= 0) {
            id sd = M(id)(M(id)(cls("MTLSamplerDescriptor"), S("alloc")), S("init")); M(void, bool)(sd, S("setSupportArgumentBuffers:"), true);
            id s = M(id, id)(dev, S("newSamplerStateWithDescriptor:"), sd); M(void, id, unsigned long)(e, S("setSamplerState:atIndex:"), s, (unsigned long)smp);
         }
         fprintf(o, "  encoder %lu bytes, texture %ld sampler %ld:", z, tex, smp);
         for (unsigned long k = 0; k < z + 16 && k < 400; k += 8) { unsigned long long w; memcpy(&w, m + k, 8); if (w != 0xeeeeeeeeeeeeeeeeull) fprintf(o, " %lu=%llx", k, w); }
         fprintf(o, "\n"); fflush(o);
      }
   }
   }
   fprintf(o, "done\n"); fclose(o); return 0;
}
__attribute__((constructor)) static void start(void) { pthread_t t; pthread_create(&t, 0, run, 0); pthread_detach(t); }
