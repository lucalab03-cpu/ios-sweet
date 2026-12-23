/*
 * air61, air64 (ios-sweet, 2026-12-23): the grain that stays on text for half a second when the App Library gives way to the home screen
 * (Luca: "lo sfondo sfocato che rimane per un secondo").
 *
 * What it is. The blur behind the library is a backdrop layer: CoreAnimation copies the screen at a quarter of its size, blurs the
 * copy and draws it back over the screen. As the gesture ends the blur's radius comes down to nothing, and the copy is still made at
 * the layer's scale of 1/4: for some 25 frames (0.4 s) the whole screen, text and all, is a quarter-size picture magnified four
 * times. In the kernel's list of passes with the names of their pipelines (air63, fetch86 and fetch87):
 *
 *    750x1670 | 190x420 ds4 | 100x215 | 194x424 n23 | 190x420 n23 | 750x1670 ...      copy, half of it, two passes of blur, back
 *    750x1670 | 190x420 ds4 | 194x424 n11 | 190x420 n11 | 750x1670 ...                a narrow blur, in one step less
 *    750x1670 | 190x420 ds4 | 190x420 sb3 | 750x1670 ...                              one of almost nothing (3 samples): the grain
 *
 * air61 (of the same day) took any blur for a blur, "sb3" too, and so never saw the frames it was made for.
 *
 * What is done (air64). CoreAnimation's Metal context has an override of that scale: a number which every copy of a backdrop reads,
 * 0 for the layer's own scale, n for 1/n. Nothing in QuartzCore sets it (it stays 0). How sharp a copy has to be follows from how
 * much it is blurred, and CoreAnimation says that by the function it picks (gaussian_blur in QuartzCore; sigma in pixels of the
 * copy): none, sb3 to 0.775, nb7 to 1.25, n11 to 1.94, n15 to 2.64, n19 to 3.37, n23 to 4.1, beyond that it halves the copy first.
 * So the number goes
 *
 *    from 0 (1/4)  to 2 when the blur is nb7 or less
 *    from 2 (1/2)  to 1 when it is sb3 or none there for three frames in a row; back to 0 when it is n19 or more
 *    from 1        to 2 when it is n11 or more there (and the next time not before nine, 27 ...); to 0 when the copy is halved
 *
 * and to 0 when the backdrop is gone. A blur is never wider than it was, and never drawn from a copy finer than it can show: the
 * full size costs some 3 ms of the GPU, in the last frames of the movement only, whose blur is a single pass by then.
 *
 * How it is told, from the draws alone: a pass of the screen's shape, smaller or not, that samples what the screen was drawn into
 * (the copy); from there the passes that sample it, one after the other, to the one that draws into that same picture of the
 * screen again. After a wider blur the first frame counts; where there was none (a gesture just beginning: the blur is about to
 * come) only the sixth. A backdrop whose own copy is half the screen's size (the notification centre's, the app switcher's) is no
 * reason to change the number.
 *
 * Where the context is. CoreAnimation asks for its textures itself, from a method of that very context, so the context's address
 * is in the callers' saved registers on the stack when rwa_texture_create runs. It is known by its first word, the class's table
 * of functions, at a place that is fixed in the QuartzCore this phone has; that build is recognised first (a hash of the few
 * instructions that read the number), and any other is left alone. What is found is checked again at every use: a live block of the
 * heap, large enough, with that first word.
 *
 * Only in the window server. Off with "air_grain=0" in /var/sweet/air.args or the abtest token "nograin". It says "air61:" and
 * "air64:" lines.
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
#define SOON (250 * MS)   /* a narrow blur this long after a wider one is its end */
#define FRAMES_ALONE 6    /* ... else after so many frames */
#define HOLD (3000 * MS)
#define WAIT 3            /* frames of a blur of almost nothing at half the size before the full size */
#define WAIT_MOST 60      /* ... after it was left again for a wider one */

/* how wide a blur is, by the function CoreAnimation draws it with */
enum { NONE, SB3, NB7, N11, N15, N19, N23, N27, WIDE };
static const char *const widths[] = { "no blur", "sb3", "nb7", "n11", "n15", "n19", "n23", "n27", "a wide blur" };

struct grain_pass {
   const void *target;
   uint64_t reads;        /* the passes before it whose targets it samples, a bit each */
   uint32_t w, h;
   uint32_t blur;         /* the widest of its pipelines' */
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
   uint32_t divisor;                    /* the number, as set by us: 0, 2 or 1 */
   uint32_t w, h;                       /* the screen's picture then */
   uint64_t since, blurred_at, off_at, hold_until;
   unsigned narrow;                     /* frames in a row whose copy was at the layer's scale with a narrow blur or none */
   unsigned here;                       /* frames since the number last changed */
   unsigned frames, sharp;              /* since it left 0: all, and those with 1 */
   unsigned calm, wait;                 /* frames in a row of sb3 or none with 2, and how many are waited for */
   unsigned missing, quick;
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
             "copied as sharp as its blur lets it show", why ? why : "");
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
      const uint32_t was = __atomic_load_n(number, __ATOMIC_RELAXED);

      if (was != 0 && was != grain.divisor)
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
static uint32_t
grain_blur(const char *label)
{
   uint32_t widest = NONE;

   for (const char *t = label ? strstr(label, "_T") : NULL; t != NULL; t = strstr(t, "_T")) {
      uint32_t blur = NONE;

      t += 2;
      if (strncmp(t, "sb3", 3) == 0)
         blur = SB3;
      else if (strncmp(t, "nb7", 3) == 0)
         blur = NB7;
      else if (t[0] == 'n' && t[1] >= '0' && t[1] <= '9')
         blur = atoi(t + 1) <= 11 ? N11 : atoi(t + 1) <= 15 ? N15 : atoi(t + 1) <= 19 ? N19 : atoi(t + 1) <= 23 ? N23 : N27;
      else if (strncmp(t, "db2", 3) == 0 || strncmp(t, "db4", 3) == 0 || strncmp(t, "vrd", 3) == 0 || strncmp(t, "vrb", 3) == 0)
         blur = WIDE;
      if (blur > widest)
         widest = blur;
   }
   return widest;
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
   const uint32_t blur = grain_blur(label);
   if (blur > p->blur)
      p->blur = blur;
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

/* how many times smaller than the screen a picture of its shape is: 1, 2, 4 (three times and more), or 0: not of its shape */
static unsigned
grain_scale(const struct grain_pass *p, uint32_t w, uint32_t h)
{
   const uint64_t across = (uint64_t)w * p->h, down = (uint64_t)h * p->w;   /* equal for the same shape */

   if (grain_as_big(p, w, h))
      return 1;
   if ((uint64_t)p->w * p->h < SMALL || across * 100 > down * 103 || down * 100 > across * 103)
      return 0;
   return p->w * 29 <= w * 10 && p->h * 29 <= h * 10 ? 4 : p->w * 19 <= w * 10 && p->h * 19 <= h * 10 ? 2 : 0;
}

struct grain_seen {
   unsigned scale;        /* of the screen's copy that goes back on it: 1, 2 or 4; 0: there is none */
   uint32_t blur;         /* the widest on its way */
};

/* what becomes of the copies of the screen in this command buffer: of those at the smallest scale, the one blurred most */
static struct grain_seen
grain_backdrop(const struct grain_pass *pass, unsigned n, uint32_t w, uint32_t h)
{
   struct grain_seen seen = { 0, NONE };

   for (unsigned i = 1; i < n; i++) {
      const unsigned scale = grain_scale(&pass[i], w, h);
      const void *screen = NULL;

      /* (the smallest scale of ours: a backdrop that is half the size by itself says nothing while the number is 0) */
      if (scale == 0 || (grain.divisor == 0 && scale != 4))
         continue;
      for (unsigned j = 0; j < i && screen == NULL; j++) {
         if ((pass[i].reads >> j & 1) && pass[j].target != pass[i].target && grain_as_big(&pass[j], w, h))
            screen = pass[j].target;
      }
      if (screen == NULL)
         continue;

      uint64_t way = UINT64_C(1) << i;
      uint32_t blur = pass[i].blur;
      for (unsigned k = i + 1; k < n; k++) {
         if ((pass[k].reads & way) == 0)
            continue;
         if (pass[k].target == screen) {
            if (scale > seen.scale || (scale == seen.scale && blur > seen.blur))
               seen = (struct grain_seen){ scale, blur };
            break;
         }
         way |= UINT64_C(1) << k;
         if (pass[k].blur > blur)
            blur = pass[k].blur;
         /* a wide one is drawn from a picture half the copy's size (some of those pipelines have a name without a function) */
         if (pass[k].w * 10 <= pass[i].w * 7)
            blur = WIDE;
      }
   }
   return seen;
}

/* back to the layer's scale */
static void
grain_off(uint64_t now, const char *why)
{
   (void)grain_set(0);
   grain.divisor = 0;
   grain.off_at = now;
   grain.narrow = 0;
   grain.all_frames += grain.frames;
   if (++grain.times <= 40 || grain.times % 32 == 0)
      grain_say("air64: %u: the screen copied sharper for %u frames, %u of them at full size, %.0f ms, until %s (%u frames in all)",
                grain.times, grain.frames, grain.sharp, (double)(now - grain.since) / 1e6, why, grain.all_frames);
}

/* the backdrop was at the layer's scale in this one: is it to be sharper from the next on? */
static void
grain_while_off(uint64_t now, struct grain_seen seen, uint32_t w, uint32_t h)
{
   if (seen.scale != 4 || seen.blur > NB7) {
      if (seen.scale == 4)
         grain.blurred_at = now;
      grain.narrow = 0;
      return;
   }
   grain.narrow++;
   if (now < grain.hold_until)
      return;
   if (now - grain.blurred_at > SOON && now - grain.off_at > SOON && grain.narrow < FRAMES_ALONE)
      return;

   const uint32_t to = seen.blur == NONE ? 1 : 2;

   if (grain_set(to) == 0) {
      if (grain.idle++ == 0)
         grain_say("air64: the screen is copied small and hardly blurred, and no context of CoreAnimation's is known yet");
      return;
   }
   grain.divisor = to;
   grain.w = w;
   grain.h = h;
   grain.since = now;
   grain.here = grain.frames = grain.sharp = grain.missing = grain.calm = 0;
   grain.wait = WAIT;
}

static void
grain_while_on(uint64_t now, struct grain_seen seen)
{
   const unsigned mine = grain.divisor;

   grain.frames++;
   grain.here++;
   grain.sharp += seen.scale == 1;
   if (seen.scale == 0) {
      if (++grain.missing >= 2)
         grain_off(now, "the backdrop was gone");
      return;
   }
   grain.missing = 0;
   if (seen.scale != mine) {
      /* the frame that was being drawn when the number changed; if they stay so the number has no effect: another context's
       * copies, or none of CoreAnimation's */
      if (grain.here > 3) {
         grain.hold_until = now + HOLD;
         grain_off(now, "it was seen to have no effect");
      }
      return;
   }

   uint32_t to = mine;

   if (mine == 2) {
      grain.calm = seen.blur <= SB3 ? grain.calm + 1 : 0;
      to = seen.blur >= N19 ? 0 : seen.blur == NONE || grain.calm >= grain.wait ? 1 : 2;
   } else {
      to = seen.blur >= N27 ? 0 : seen.blur >= N11 ? 2 : 1;
   }
   if (to == 0) {
      /* (a blur that comes and goes: not again for a while) */
      grain.quick = grain.frames < 8 ? grain.quick + 1 : 0;
      if (grain.quick >= 3) {
         grain.quick = 0;
         grain.hold_until = now + HOLD;
      }
      grain.blurred_at = now;
      grain_off(now, widths[seen.blur]);
   } else if (to != mine && grain_set(to) != 0) {
      if (to == 2)
         grain.wait = grain.wait * 3 < WAIT_MOST ? grain.wait * 3 : WAIT_MOST;
      grain.divisor = to;
      grain.here = grain.calm = 0;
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
   if (grain.divisor != 0) {
      const struct grain_pass screen = { .w = w, .h = h };
      if (!grain_as_big(&screen, grain.w, grain.h))
         return;      /* not the screen's */
      w = grain.w;
      h = grain.h;
   }

   const uint64_t now = grain_now();
   const struct grain_seen seen = grain_backdrop(pass, n, w, h);
   if (grain.divisor != 0)
      grain_while_on(now, seen);
   else
      grain_while_off(now, seen, w, h);
}
