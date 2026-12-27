/* The test of cache-words-lamu.txt's two words for CoreAnimation: a pipeline is asked for by its name, so every name must say all of what the pipeline is. This library, put
 * into a program that has QuartzCore (sweetinject=...,SpringBoard), reads the names in /usr/local/lib/decnames.txt (one a line: the labels of the pipelines in our driver's
 * journal, without "com.apple.coreanimation.") with CoreAnimation's own Spec::decode_name, writes each again with Spec::encode_segment and FragmentShader::Spec::name, and
 * says in /var/tmp/dec.txt which are not the same. 27/12/2026, in QEMU: 756 names, 756 the same. The addresses are 24A446's.
 *   cc -O2 -dynamiclib -install_name /usr/local/lib/deccheck.dylib coreanimation-names.c -Wl,-adhoc_codesign */
typedef const void *CFStringRef;
#define kCFStringEncodingUTF8 0x08000100
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
static void run(void *x)
{
   (void)x;
   sleep(5);
   intptr_t slide = 0; const void *img = 0;
   for (uint32_t i = 0; i < _dyld_image_count(); i++) {
      const char *n = _dyld_get_image_name(i);
      if (n && strstr(n, "/QuartzCore.framework/QuartzCore")) { slide = _dyld_get_image_vmaddr_slide(i); img = _dyld_get_image_header(i); }
   }
   FILE *o = fopen("/var/tmp/dec.txt", "w"), *f = fopen("/usr/local/lib/decnames.txt", "r");
   if (!o) return;
   fprintf(o, "slide %lx image %p names %p\n", (long)slide, img, (void *)f); fflush(o);
   if (!img || !f) { fclose(o); return; }
   void (*decode)(void *, const char *) = (void *)(0x18452f5e4 + slide);
   CFStringRef (*segment)(void *) = (void *)(0x184525350 + slide);
   CFStringRef (*name)(void *) = (void *)(0x184525514 + slide);
   unsigned char (*CFStringGetCString)(CFStringRef, char *, long, unsigned) = (void *)dlsym(RTLD_DEFAULT, "CFStringGetCString");
   if (!CFStringGetCString) return;
   char line[512]; unsigned n = 0, same = 0, bad = 0, diff = 0;
   while (fgets(line, sizeof line, f)) {
      line[strcspn(line, "\n")] = 0;
      unsigned char spec[256] = {0};
      decode(spec, line); n++;
      if (spec[0x17] & 1) { bad++; fprintf(o, "REFUSED %s\n", line); continue; }
      char a[256] = "", b[256] = "", both[520];
      CFStringRef s = segment(spec), t = name(spec);
      if (s) CFStringGetCString(s, a, sizeof a, kCFStringEncodingUTF8);
      if (t) CFStringGetCString(t, b, sizeof b, kCFStringEncodingUTF8);
      snprintf(both, sizeof both, "%s_%s", a, b);
      if (!strcmp(both, line)) same++; else { diff++; fprintf(o, "DIFFERENT %s -> %s\n", line, both); }
   }
   fprintf(o, "%u names: %u the same, %u refused, %u different\n", n, same, bad, diff);
   fclose(o);
}
__attribute__((constructor)) static void init(void) { dispatch_async_f(dispatch_get_global_queue(0, 0), 0, run); }
