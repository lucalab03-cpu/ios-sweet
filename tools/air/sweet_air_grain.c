/*
 * air61 (ios-sweet, 2026-12-23): the grain that stays on text for half a second when the App Library gives way to the home screen
 * (Luca: "lo sfondo sfocato che rimane per un secondo").
 *
 * What it is. The blur behind the library is a backdrop layer: CoreAnimation copies the screen at a quarter of its size, blurs the
 * copy and draws it back over the screen. When the gesture ends the blur's radius comes to zero, and CoreAnimation then leaves out
 * the blur's passes but not the copy, which is still made at the layer's scale of 1/4: for 11 to 25 frames (0.2-0.7 s) the whole
 * screen, text and all, is a quarter-size picture magnified four times. In the kernel's list of passes (fetch84, fetch85):
 *
 *    750x1670 | 190x420 | 100x215 | 194x424 | 190x420 | 750x1670 ...      copy, two passes of blur, colours, back
 *    750x1670 | 190x420 | 194x424 | 190x420 | 750x1670 ...                its last 80 ms: one pass of blur
 *    750x1670 | 190x420 | 190x420 | 750x1670 ...                          copy, colours, back: the grain
 *
 * What is done. CoreAnimation's Metal context has an override of that scale: a number which every copy of a backdrop reads, 0 for
 * the layer's own scale, n for 1/n. Nothing in QuartzCore sets it (it stays 0). Here it becomes 1 while the screen is copied
 * without a blur: the copy is then full size and what is drawn back is the screen itself. It goes back to 0 as soon as a blur
 * begins again (which wants the small copy: it is what makes it cheap) or the backdrop is gone. About 2 ms more of the GPU's time
 * in those frames only, which have 8 to spare.
 *
 * How it is told, from the draws alone: a pass a third of the screen's size or less, of its shape, that samples what the screen
 * was drawn into (the copy); from there the passes that sample it, one after the other, to the one that draws into a picture of
 * the screen's size again. A blur on that way shows by its pipelines' names (their function: n11, sb3 ...) and by targets of other
 * sizes than the copy's. After a blur it counts at the first frame; where no blur was (a gesture just beginning: the blur is about
 * to come, and its first frame would be drawn from a full-size copy, some 5 ms dearer) only after 6.
 *
 * Where the context is. CoreAnimation asks for its textures itself, from a method of that very context, so the context's address
 * is in the callers' saved registers on the stack when rwa_texture_create runs. It is known by its first word, the class's table
 * of functions, at a place that is fixed in the QuartzCore this phone has; that build is recognised first (a hash of the few
 * instructions that read the number), and any other is left alone. What is found is checked again at every use: a live block of the
 * heap, large enough, with that first word.
 *
 * Only in the window server. Off with "air_grain=0" in /var/sweet/air.args or the abtest token "nograin". It says "air61:" lines.
 */
#include <dlfcn.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sweet_air_grain.h"

void sweet_air_line(const char *text, size_t len);

/* QuartzCore of iOS 16.7.16 for this phone's kind of processor, as linked into the system's cache (before the slide) */
#define QC_HEADER    UINT64_C(0x188284000)
#define QC_READS     UINT64_C(0x1883194d8)   /* where a copy takes its scale: the layer's, then the context's number */
#define QC_READS_N   18                      /* instructions */
#define QC_READS_FNV UINT64_C(0xf051e1234c590176)
#define QC_TABLE     UINT64_C(0x1d5b2ffe8)   /* the Metal context's table of functions: its first word */
#define QC_ENTRY     0x310                   /* one of them, to know the table by */
#define QC_ENTRY_AT  UINT64_C(0x18834d3b8)
#define CONTEXT_SIZE 0xf10
#define CONTEXT_DIVISOR 0x1f8

#define CONTEXTS 4        /* kept at once */
#define PASSES 64         /* of a command buffer; one with more is not judged */
#define STACK 16384       /* bytes of it looked through */
#define SMALL 40000       /* pixels of the smallest copy that counts */
#define SCREEN 300000     /* ... and of the smallest screen */

#define MS UINT64_C(1000000)
#define SOON (250 * MS)   /* a copy without a blur this long after one with it is its end */
#define FRAMES_ALONE 6    /* ... else after so many */
#define HOLD (3000 * MS)

enum { BLURS = 1, SHRINKS = 2 };                    /* what a pass's pipelines do, by their names */
enum { NO_BACKDROP, BLURRED, PLAIN };               /* the whole screen's backdrop in a command buffer */

struct grain_pass {
   const void *target;
   uint64_t reads;        /* the passes before it whose targets it samples, a bit each */
   uint32_t w, h;
   uint32_t does;
};

/* a command buffer is encoded by one thread, from its first draw to its end */
static __thread struct {
   unsigned n;
   bool more;
   struct grain_pass pass[PASSES];
} buffer;

static struct {
   int known;                           /* 1: this process's QuartzCore is the one above; -1: left alone; 0: not looked yet */
   uintptr_t table;
   size_t (*size_of)(const void *);     /* malloc_size */
   void *(*stack_top)(pthread_t);       /* pthread_get_stackaddr_np */

   pthread_mutex_t lock;                /* the contexts */
   uintptr_t context[CONTEXTS];         /* the newest first */
   unsigned contexts, looks;

   /* the rest under the library's own lock (rwa_render_draw's and rwa_flush_seq's) */
   bool on;                             /* the number is 1 */
   uint32_t w, h;                       /* the screen's picture then */
   uint64_t since, blurred_at, off_at, hold_until;
   unsigned plain;                      /* frames in a row whose copy had no blur, with the number 0 */
   unsigned frames, base, need, most, missing, quick;
   unsigned times, all_frames, idle;
} grain = { .lock = PTHREAD_MUTEX_INITIALIZER };

static void grain_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void
grain_say(const char *fmt, ...)
{
   char line[300];
   va_list ap;

   va_start(ap, fmt);
   const int n = vsnprintf(line, sizeof(line), fmt, ap);
   va_end(ap);
   if (n > 0)
      sweet_air_line(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
}

static uint64_t
grain_now(void)
{
   struct timespec t;

   clock_gettime(CLOCK_MONOTONIC, &t);
   return (uint64_t)t.tv_sec * 1000 * MS + (uint64_t)t.tv_nsec;
}

/* ---- the context ---- */

/* why it is left alone, or NULL with everything known */
static const char *
grain_quartzcore(void)
{
   const char *phase = getenv("SWEET_AB_PHASE");
   char text[1024] = "";
   FILE *f = fopen("/var/sweet/air.args", "r");
   Dl_info image, place;

   if (f != NULL) {
      text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
      fclose(f);
   }
   if (strstr(text, "air_grain=0") != NULL || (phase != NULL && strstr(phase, "nograin") != NULL))
      return "switched off";

   void *any = dlsym(RTLD_DEFAULT, "CACurrentMediaTime");
   if (any == NULL || dladdr(any, &image) == 0 || image.dli_fbase == NULL)
      return "no QuartzCore here";

   const uint64_t slide = (uint64_t)(uintptr_t)image.dli_fbase - QC_HEADER;
   const uint32_t *reads = (const uint32_t *)(uintptr_t)(QC_READS + slide);
   if (dladdr(reads, &place) == 0 || place.dli_fbase != image.dli_fbase)
      return "another QuartzCore (shorter)";

   uint64_t fnv = UINT64_C(14695981039346656037);
   for (unsigned i = 0; i < QC_READS_N; i++)
      fnv = (fnv ^ reads[i]) * UINT64_C(1099511628211);
   if (fnv != QC_READS_FNV)
      return "another QuartzCore";

   grain.table = (uintptr_t)(QC_TABLE + slide);
   if (*(const uintptr_t *)(grain.table + QC_ENTRY) != (uintptr_t)(QC_ENTRY_AT + slide))
      return "the context's table is not where it was";
   grain.size_of = (size_t (*)(const void *))dlsym(RTLD_DEFAULT, "malloc_size");
   grain.stack_top = (void *(*)(pthread_t))dlsym(RTLD_DEFAULT, "pthread_get_stackaddr_np");
   if (grain.size_of == NULL || grain.stack_top == NULL)
      return "malloc_size or pthread_get_stackaddr_np is missing";
   return NULL;
}

static void
grain_know(void)
{
   if (strncmp(getprogname(), "backboardd", 10) != 0) {
      __atomic_store_n(&grain.known, -1, __ATOMIC_RELEASE);
      return;
   }
   const char *why = grain_quartzcore();

   grain_say("air61: the whole screen's backdrop %s%s", why ? "copied at its layer's scale, as before: " :
             "copied at full size once its blur has gone", why ? why : "");
   __atomic_store_n(&grain.known, why ? -1 : 1, __ATOMIC_RELEASE);
}

/* a context alive at this address? (malloc_size answers 0 for whatever is not the start of a block of the heap) */
static bool
grain_context(uintptr_t at)
{
   return (at & 15) == 0 && at >= UINT64_C(0x100000000) && at < UINT64_C(0x1000000000) &&
          grain.size_of((const void *)at) >= CONTEXT_SIZE && *(const uintptr_t *)at == grain.table;
}

/* those on this thread's stack, from here up, each once: how many, and how far up. All of them, not the nearest alone: a place no
 * function has written since may still hold another one, from an earlier call. */
static __attribute__((noinline)) unsigned
grain_on_stack(uintptr_t found[CONTEXTS], size_t up[CONTEXTS], bool any)
{
   uintptr_t saved[10] = { 0 };
   unsigned count = 0;
   const uintptr_t from = (uintptr_t)saved, top = (uintptr_t)grain.stack_top(pthread_self());

   /* what no function since has saved is still in its register */
   __asm__ volatile("stp x19, x20, [%0]\n\tstp x21, x22, [%0, #16]\n\tstp x23, x24, [%0, #32]\n\t"
                    "stp x25, x26, [%0, #48]\n\tstp x27, x28, [%0, #64]" : : "r"(saved) : "memory");
   if (top <= from)
      return 0;

   const uintptr_t end = top - from > STACK ? from + STACK : top;
   for (uintptr_t at = from; at + sizeof(uintptr_t) <= end && count < CONTEXTS; at += sizeof(uintptr_t)) {
      const uintptr_t word = *(const volatile uintptr_t *)at;
      unsigned i = 0;

      /* blocks of that size begin at multiples of 512 (the heap's small blocks); `any`: do not count on it */
      if (word == 0 || (!any && (word & 511) != 0))
         continue;
      while (i < count && found[i] != word)
         i++;
      if (i < count || !grain_context(word))
         continue;
      up[count] = at - from;
      found[count++] = word;
   }
   return count;
}

void
sweet_air61_look(unsigned width, unsigned height)
{
   static pthread_once_t once = PTHREAD_ONCE_INIT;
   uintptr_t found[CONTEXTS];
   size_t up[CONTEXTS];

   pthread_once(&once, grain_know);
   if (__atomic_load_n(&grain.known, __ATOMIC_ACQUIRE) <= 0)
      return;
   /* every texture until one is found; then the large ones, which are few: another context may be the one that matters */
   const unsigned have = __atomic_load_n(&grain.contexts, __ATOMIC_RELAXED);
   if (have != 0 && (uint64_t)width * height < SMALL)
      return;

   const unsigned looks = __atomic_add_fetch(&grain.looks, 1, __ATOMIC_RELAXED);
   const unsigned count = grain_on_stack(found, up, have == 0 && looks % 8 == 0);
   if (count == 0 && have == 0 && looks == 512)
      grain_say("air61: no Metal context of CoreAnimation's on the stacks of %u textures' makers so far", looks);

   for (unsigned k = 0; k < count; k++) {
      unsigned i = 0, kept = 0;

      pthread_mutex_lock(&grain.lock);
      while (i < CONTEXTS && grain.context[i] != found[k])
         i++;
      const bool new_one = i == CONTEXTS;
      if (new_one) {
         memmove(&grain.context[1], &grain.context[0], (CONTEXTS - 1) * sizeof(grain.context[0]));
         grain.context[0] = found[k];
      }
      for (i = 0; i < CONTEXTS; i++)
         kept += grain.context[i] != 0;
      __atomic_store_n(&grain.contexts, kept, __ATOMIC_RELAXED);
      pthread_mutex_unlock(&grain.lock);
      if (new_one)
         grain_say("air61: a Metal context of CoreAnimation's found, %zu bytes up the stack of a %ux%u texture's maker (look %u, "
                   "%u known)", up[k], width, height, looks, kept);
   }
}

/* the number set in every context known; how many those are */
static unsigned
grain_set(uint32_t divisor)
{
   unsigned set = 0, count = 0;

   pthread_mutex_lock(&grain.lock);
   for (unsigned i = 0; i < CONTEXTS; i++) {
      const uintptr_t at = grain.context[i];

      if (at == 0)
         continue;
      if (!grain_context(at)) {
         grain.context[i] = 0;   /* gone */
         continue;
      }
      grain.context[i] = 0;
      grain.context[count++] = at;

      uint32_t *number = (uint32_t *)(at + CONTEXT_DIVISOR);
      if (__atomic_load_n(number, __ATOMIC_RELAXED) > 1)
         continue;               /* somebody else's: not ours to change */
      __atomic_store_n(number, divisor, __ATOMIC_RELEASE);
      set++;
   }
   __atomic_store_n(&grain.contexts, count, __ATOMIC_RELAXED);
   pthread_mutex_unlock(&grain.lock);
   return set;
}

/* ---- the frames ---- */

/* CoreAnimation names its pipelines by what they are made of: "PBGRAXm_Tn11A2Xhf_Isrc" samples through its function n11 */
static unsigned
grain_does(const char *label)
{
   unsigned does = 0;

   for (const char *t = label ? strstr(label, "_T") : NULL; t != NULL; t = strstr(t, "_T")) {
      t += 2;
      if (strncmp(t, "nb7", 3) == 0 || (t[0] == 'n' && t[1] >= '0' && t[1] <= '9') || strncmp(t, "sb3", 3) == 0 ||
          strncmp(t, "db2", 3) == 0 || strncmp(t, "db4", 3) == 0 || strncmp(t, "vrd", 3) == 0 || strncmp(t, "vrb", 3) == 0)
         does |= BLURS;
      else if (strncmp(t, "ds4", 3) == 0 || strncmp(t, "ds6", 3) == 0 || strncmp(t, "ds8", 3) == 0)
         does |= SHRINKS;
   }
   return does;
}

void
sweet_air61_draw(const void *target, unsigned width, unsigned height, const void *const *sampled, unsigned count,
                 const char *label)
{
   if (__atomic_load_n(&grain.known, __ATOMIC_ACQUIRE) <= 0 || target == NULL)
      return;

   struct grain_pass *p = buffer.n != 0 ? &buffer.pass[buffer.n - 1] : NULL;
   if (p == NULL || p->target != target || p->w != width || p->h != height) {
      if (buffer.n == PASSES) {
         buffer.more = true;
         return;
      }
      p = &buffer.pass[buffer.n++];
      *p = (struct grain_pass){ .target = target, .w = width, .h = height };
   }
   p->does |= grain_does(label);
   for (unsigned i = 0; i < count; i++) {
      for (unsigned k = 0; sampled[i] != NULL && k + 1 < buffer.n; k++) {
         if (buffer.pass[k].target == sampled[i])
            p->reads |= UINT64_C(1) << k;
      }
   }
}

/* of the screen's size, but for the border a copy or a blur has around it */
static bool
grain_as_big(const struct grain_pass *p, uint32_t w, uint32_t h)
{
   return p->w + 8 >= w && p->w <= w + 8 && p->h + 8 >= h && p->h <= h + 8;
}

/* the screen's shape, `tenths` / 10 times smaller or more */
static bool
grain_small(const struct grain_pass *p, uint32_t w, uint32_t h, unsigned tenths)
{
   const uint64_t across = (uint64_t)w * p->h, down = (uint64_t)h * p->w;   /* equal for the same shape */

   return p->w * p->h >= SMALL && p->w * tenths <= w * 10 && p->h * tenths <= h * 10 && across * 100 <= down * 103 &&
          down * 100 <= across * 103;
}

/* what becomes of the small copies of the screen in this command buffer */
static int
grain_backdrop(const struct grain_pass *pass, unsigned n, uint64_t big, uint32_t w, uint32_t h)
{
   int seen = NO_BACKDROP;

   for (unsigned i = 1; i < n; i++) {
      if ((pass[i].reads & big) == 0 || !grain_small(&pass[i], w, h, 29))
         continue;

      uint64_t way = UINT64_C(1) << i;
      bool blurred = (pass[i].does & BLURS) != 0;
      for (unsigned k = i + 1; k < n; k++) {
         if ((pass[k].reads & way) == 0)
            continue;
         if (big >> k & 1) {
            /* back on the screen */
            if (blurred)
               return BLURRED;
            seen = PLAIN;
            break;
         }
         way |= UINT64_C(1) << k;
         blurred |= (pass[k].does & BLURS) != 0 || pass[k].w != pass[i].w || pass[k].h != pass[i].h;
      }
   }
   return seen;
}

static void
grain_off(uint64_t now, const char *why)
{
   (void)grain_set(0);
   grain.on = false;
   grain.off_at = now;
   grain.plain = 0;
   grain.all_frames += grain.frames;
   if (++grain.times <= 40 || grain.times % 32 == 0)
      grain_say("air61: %u: the screen copied at full size for %u frames, %.0f ms, until %s (%u frames in all)", grain.times,
                grain.frames, (double)(now - grain.since) / 1e6, why, grain.all_frames);
}

/* the backdrop was at the layer's scale in this one: is it to be full size from the next on? */
static void
grain_while_off(uint64_t now, int seen, unsigned bigs, uint32_t w, uint32_t h)
{
   if (seen == BLURRED)
      grain.blurred_at = now;
   if (seen != PLAIN) {
      grain.plain = 0;
      return;
   }
   grain.plain++;
   if (now < grain.hold_until)
      return;
   if (now - grain.blurred_at > SOON && now - grain.off_at > SOON && grain.plain < FRAMES_ALONE)
      return;
   if (grain_set(1) == 0) {
      if (grain.idle++ == 0)
         grain_say("air61: the screen is copied small and not blurred, and no context of CoreAnimation's is known yet");
      return;
   }
   grain.on = true;
   grain.w = w;
   grain.h = h;
   grain.since = now;
   grain.frames = grain.missing = grain.most = 0;
   grain.base = bigs;
   grain.need = bigs + 1;       /* the copy is one of the big pictures now */
}

static void
grain_while_on(uint64_t now, const struct grain_pass *pass, unsigned n, uint64_t big, unsigned bigs, int seen)
{
   bool blur = false, small = false;

   grain.frames++;
   for (unsigned i = 1; i < n; i++) {
      if ((pass[i].reads & big) == 0)
         continue;
      blur |= pass[i].does != 0;                             /* a blur, or the shrinking it begins with, of a full-size copy */
      small |= grain_small(&pass[i], grain.w, grain.h, 19);
   }
   /* (the frame that was being drawn when the number changed still has the small copy, whose pipeline may be a shrinking one) */
   if (blur && !(small && seen == PLAIN)) {
      grain.quick = grain.frames < 8 ? grain.quick + 1 : 0;
      if (grain.quick >= 3) {
         grain.quick = 0;
         grain.hold_until = now + HOLD;
      }
      grain.blurred_at = now;
      grain_off(now, "a blur began");
      return;
   }
   if (small && grain.frames > 3) {
      /* it has no effect: some other context's copies, or none of CoreAnimation's */
      grain.hold_until = now + HOLD;
      grain_off(now, "it was seen to have no effect");
      return;
   }
   if (grain.frames <= 3) {
      if (bigs > grain.most)
         grain.most = bigs;
      if (grain.frames == 3 && grain.most < grain.need)
         grain.need = grain.base;
      if (grain.frames < 3 || grain.most >= grain.need)
         return;
   }
   if (bigs >= grain.need) {
      grain.missing = 0;
   } else if (++grain.missing >= 2) {
      grain_off(now, "the backdrop was gone");
   }
}

void
sweet_air61_sent(void)
{
   const struct grain_pass *pass = buffer.pass;
   const unsigned n = buffer.n;
   const bool more = buffer.more;
   uint32_t w = 0, h = 0;

   buffer.n = 0;
   buffer.more = false;
   if (n < 2 || more || __atomic_load_n(&grain.known, __ATOMIC_ACQUIRE) <= 0)
      return;

   for (unsigned i = 0; i < n; i++) {
      if ((uint64_t)pass[i].w * pass[i].h > (uint64_t)w * h) {
         w = pass[i].w;
         h = pass[i].h;
      }
   }
   if ((uint64_t)w * h < SCREEN)
      return;
   if (grain.on) {
      const struct grain_pass screen = { .w = w, .h = h };
      if (!grain_as_big(&screen, grain.w, grain.h))
         return;      /* not the screen's */
      w = grain.w;
      h = grain.h;
   }

   uint64_t big = 0;
   unsigned bigs = 0;
   for (unsigned i = 0; i < n; i++) {
      if (grain_as_big(&pass[i], w, h)) {
         big |= UINT64_C(1) << i;
         bigs++;
      }
   }

   const uint64_t now = grain_now();
   const int seen = grain_backdrop(pass, n, big, w, h);
   if (grain.on)
      grain_while_on(now, pass, n, big, bigs, seen);
   else
      grain_while_off(now, seen, bigs, w, h);
}
