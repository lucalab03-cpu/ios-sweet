/*
 * air32 (ios-sweet): the AIR -> NIR translations of the render pipelines kept on disk between boots.
 *
 * Why: every boot the warm-up builds the 204 pipelines of rwm-recipes.txt again, and most of that is the translation of
 * Metal's AIR into NIR (air_fetch45: "197 made: 10.8 s translating, 2.6 s compiling"; round 49 with the A75s at 2 GHz
 * still 9 s). The modules, the entry points and the function constants are the same every boot, so is the NIR.
 *
 * Where the idea comes from (2026-12-18 research):
 *  - HakiOS-MTK mali-native cbf4dcc, 7b017da, 0891deb ("a stage cache, compiled on the Mac, loaded on the phone"): a
 *    stage keyed by a hash of everything its compile takes -- the stage, the entry, the module, the function constants
 *    by index, the switches that change a compile, the format's version -- one record a key, missed keys compiled as
 *    before. Their cache is filled on a Mac; ours cannot be (the QuartzCore library is Apple's and stays on the phone),
 *    so the phone fills it itself: the first boot after a new library translates and stores, the next ones load.
 *  - Mesa's own shader caches (src/util/disk_cache.c, panfrost's pan_disk_cache.c): a key made of the driver build's
 *    identity and the inputs, entries written whole and checked when read, nir_serialize()/nir_deserialize() for NIR.
 *    We do not turn on Mesa's disk cache (-Dshader-cache=disabled in air-ios.yml, and panfrost finds its build by an ELF
 *    build-id, which a Mach-O image has not): what we keep is the step before the compile, our own frontend's output.
 *  - iDroid (Mali-G52 on another port) keeps its pipeline cache between boots for the same reason.
 *
 * What is kept: the NIR air_to_nir() gave back (serialized before anything changes it) and the air_shader_info it filled.
 * The key (SHA-1): this library's LC_UUID (a new libsweet-air.dylib starts an empty cache), the stage, the entry point, the
 * module's bytes, the function constants the runtime handed over (index and value, in their order), and the whole of
 * /var/sweet/air.args (the translator's own switches -- air_fetchtest, air_nocompact, air_nopred -- are read from there).
 * A record: header (magic, version, key, payload size, SHA-1 of the payload), then the payload; anything that does not
 * match is not used and the file is removed. Files are written to a temporary name and renamed, so a reader never sees
 * half of one.
 *
 * Where: /var/tmp/aircache/<UUID>-v1/<key>.nir (not a name beginning with "sweet": sweet-boot copies those files of
 * /var/tmp into the outbox). The first process of a new library removes the other builds' directories.
 * air.args: air_cache=0 neither reads nor writes; air_cache=2 writes and does not read (to fill it again).
 * Said in sweetair.log: where it is (once a process), a record that could not be used, and the counts in the "!rwm
 * pipelines" line every 10 s.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifdef __APPLE__
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <sys/sysctl.h>
#endif

#include "nir.h"
#include "nir_serialize.h"
#include "nir_air.h"
#include "air_metal.h"
#include "util/blob.h"
#include "util/mesa-sha1.h"
#include "util/os_time.h"
#include "util/ralloc.h"

#include "sweet_air_cache.h"

#ifndef SWEET_AIR_CACHE_DIR
#define SWEET_AIR_CACHE_DIR "/var/tmp/aircache"
#endif
#ifndef SWEET_AIR_ARGS_FILE
#define SWEET_AIR_ARGS_FILE "/var/sweet/air.args"
#endif
#define CACHE_FORMAT 1
#define CACHE_MAGIC "SWAIRC01"
#define CACHE_MAX_FILE (64u << 20)
#define CACHE_MAX_STORES 4096   /* records a process writes at most */

/*
 * The records hold air_shader_info and its arrays as this build lays them out, pointers put back when read. A field
 * added to one of these structs changes its size and stops the build here: look whether it is a pointer, which must be
 * written and read like `name` below, then change the size and CACHE_FORMAT.
 */
_Static_assert(sizeof(void *) != 8 || sizeof(struct air_shader_info) == 104, "air_shader_info changed: see sweet_air_cache.c");
_Static_assert(sizeof(void *) != 8 || sizeof(struct air_resource) == 128, "air_resource changed: see sweet_air_cache.c");
_Static_assert(sizeof(void *) != 8 || sizeof(struct air_varying) == 24, "air_varying changed: see sweet_air_cache.c");
_Static_assert(sizeof(void *) != 8 || sizeof(struct air_vertex_attribute) == 56,
               "air_vertex_attribute changed: see sweet_air_cache.c");

void sweet_air_line(const char *text, size_t len);

struct record_header {
   char magic[8];
   uint32_t format;
   uint32_t header_size;
   uint8_t key[20];
   uint8_t sum[20];            /* SHA-1 of the payload */
   uint64_t payload_size;
};

static pthread_once_t cache_once = PTHREAD_ONCE_INIT;
static bool cache_on, cache_read;
static char cache_dir[160];
static uint8_t cache_uuid[16];
static char *cache_args;        /* /var/sweet/air.args as it is, for the key */
static size_t cache_args_size;
static uint64_t n_hits, n_misses, n_stored, n_bad, n_store_failed, n_hit_ns;
/* air34: what panfrost compiled from it (sweet_air_blob_*, called by pan_disk_cache.c) */
static bool blob_on;
static char boot_args[1024];
static uint64_t b_hits, b_misses, b_stored, b_stored_all, b_bad, b_store_failed, b_hit_ns;

static void
say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void
say(const char *fmt, ...)
{
   char line[400];
   va_list ap;

   va_start(ap, fmt);
   int n = vsnprintf(line, sizeof(line), fmt, ap);
   va_end(ap);
   if (n > 0)
      sweet_air_line(line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line) - 1));
}

static uint64_t
now_ns(void)
{
   return (uint64_t)os_time_get_nano();
}

/* this image's LC_UUID: a different libsweet-air.dylib is a different translator */
static bool
image_uuid(uint8_t out[16])
{
#ifdef __APPLE__
   Dl_info di;

   if (!dladdr((const void *)&image_uuid, &di) || di.dli_fbase == NULL)
      return false;
   const struct mach_header_64 *mh = (const struct mach_header_64 *)di.dli_fbase;
   if (mh->magic != MH_MAGIC_64)
      return false;
   const uint8_t *p = (const uint8_t *)(mh + 1);
   for (uint32_t i = 0; i < mh->ncmds; i++) {
      const struct load_command *lc = (const struct load_command *)p;

      if (lc->cmdsize < sizeof(*lc))
         return false;
      if (lc->cmd == LC_UUID) {
         memcpy(out, ((const struct uuid_command *)lc)->uuid, 16);
         return true;
      }
      p += lc->cmdsize;
   }
   return false;
#else
   /* the host test: one translator per build of this file */
   unsigned char sha[20];

   _mesa_sha1_compute(__DATE__ " " __TIME__, sizeof(__DATE__ " " __TIME__), sha);
   memcpy(out, sha, 16);
   return true;
#endif
}

static void
read_args(void)
{
   int fd = open(SWEET_AIR_ARGS_FILE, O_RDONLY);

   cache_args = calloc(1, 4097);
   cache_args_size = 0;
   if (fd < 0 || cache_args == NULL) {
      if (fd >= 0)
         close(fd);
      return;
   }
   ssize_t n = read(fd, cache_args, 4096);
   close(fd);
   cache_args_size = n > 0 ? (size_t)n : 0;
   cache_args[cache_args_size] = '\0';
}

/* a directory of another build's records, and the records in it */
static unsigned
remove_dir(const char *path)
{
   DIR *d = opendir(path);
   struct dirent *e;
   unsigned removed = 0;

   if (d == NULL)
      return 0;
   while ((e = readdir(d)) != NULL) {
      char file[400];

      if (e->d_name[0] == '.')
         continue;
      snprintf(file, sizeof(file), "%s/%s", path, e->d_name);
      if (unlink(file) == 0)
         removed++;
   }
   closedir(d);
   rmdir(path);
   return removed;
}

static void
cache_init(void)
{
   char hex[33];

   read_args();
   if (cache_args && strstr(cache_args, "air_cache=0") != NULL) {
      say("air32: pipeline cache off (air_cache=0)");
      return;
   }
   if (!image_uuid(cache_uuid)) {
      say("air32: pipeline cache off: this library's UUID was not found");
      return;
   }
   for (unsigned i = 0; i < 16; i++)
      snprintf(hex + 2 * i, 3, "%02x", cache_uuid[i]);
   (void)mkdir(SWEET_AIR_CACHE_DIR, 0777);
   (void)chmod(SWEET_AIR_CACHE_DIR, 0777);   /* backboardd is not root; the tests are */
   snprintf(cache_dir, sizeof(cache_dir), "%s/%s-v%d", SWEET_AIR_CACHE_DIR, hex, CACHE_FORMAT);
   bool made = mkdir(cache_dir, 0777) == 0;
   (void)chmod(cache_dir, 0777);
   struct stat st;
   if (stat(cache_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
      say("air32: pipeline cache off: %s could not be made (errno %d)", cache_dir, errno);
      return;
   }
   if (made) {
      /* the first process of this library: the records of the others go */
      DIR *d = opendir(SWEET_AIR_CACHE_DIR);
      struct dirent *e;
      const char *mine = cache_dir + strlen(SWEET_AIR_CACHE_DIR) + 1;

      while (d != NULL && (e = readdir(d)) != NULL) {
         char path[400];

         if (e->d_name[0] == '.' || strcmp(e->d_name, mine) == 0)
            continue;
         snprintf(path, sizeof(path), "%s/%s", SWEET_AIR_CACHE_DIR, e->d_name);
         unsigned n = remove_dir(path);
         say("air32: the records of another build removed: %s (%u files)", e->d_name, n);
      }
      if (d != NULL)
         closedir(d);
   }
   cache_on = true;
   cache_read = !(cache_args && strstr(cache_args, "air_cache=2") != NULL);
   say("air32: pipeline cache in %s (%s)%s", cache_dir, made ? "new" : "kept from before",
       cache_read ? "" : ", air_cache=2: written, not read");
#ifdef __APPLE__
   size_t n = sizeof(boot_args) - 1;
   if (sysctlbyname("kern.bootargs", boot_args, &n, NULL, 0) != 0)
      boot_args[0] = '\0';
   boot_args[sizeof(boot_args) - 1] = '\0';
#endif
   blob_on = !(cache_args && strstr(cache_args, "air_pcache=0") != NULL);
   say("air34: compiled shaders %s", blob_on ? "kept in the same place (air_pcache=0: off)" : "not kept (air_pcache=0)");
}

void
sweet_air_cache_key(struct sweet_air_cache_key *key, char stage, const void *bitcode, size_t size, const char *entry,
                    const struct rwa_constant *given, unsigned given_count)
{
   struct mesa_sha1 ctx;
   static const char tag[] = "ios-sweet air32 translation";
   uint8_t b;
   uint32_t u;
   uint64_t q;

   pthread_once(&cache_once, cache_init);
   memset(key, 0, sizeof(*key));
   if (!cache_on || bitcode == NULL)
      return;
   _mesa_sha1_init(&ctx);
   _mesa_sha1_update(&ctx, tag, sizeof(tag));
   u = CACHE_FORMAT;
   _mesa_sha1_update(&ctx, &u, sizeof(u));
   _mesa_sha1_update(&ctx, cache_uuid, sizeof(cache_uuid));
   _mesa_sha1_update(&ctx, &stage, 1);
   b = entry != NULL;
   _mesa_sha1_update(&ctx, &b, 1);
   if (entry != NULL)
      _mesa_sha1_update(&ctx, entry, strlen(entry) + 1);
   q = size;
   _mesa_sha1_update(&ctx, &q, sizeof(q));
   _mesa_sha1_update(&ctx, bitcode, size);
   u = given ? given_count : 0;
   _mesa_sha1_update(&ctx, &u, sizeof(u));
   for (unsigned i = 0; given != NULL && i < given_count; i++) {
      u = given[i].index;
      q = given[i].bits;
      _mesa_sha1_update(&ctx, &u, sizeof(u));
      _mesa_sha1_update(&ctx, &q, sizeof(q));
   }
   q = cache_args_size;
   _mesa_sha1_update(&ctx, &q, sizeof(q));
   if (cache_args_size)
      _mesa_sha1_update(&ctx, cache_args, cache_args_size);
   /* air46: the token can differ between two phases of one boot, and a translation made with it differs */
   b = (uint8_t)sweet_air46_on();
   _mesa_sha1_update(&ctx, &b, 1);
   _mesa_sha1_final(&ctx, key->sha);
   key->ok = 1;
}

/*
 * air46 (2026-12-20): a fragment shader's interpolated `half` inputs read as Mesa reads a GLSL mediump varying.
 * air_to_nir.c widens every 16-bit varying to 32 bits on both sides (their 24 October fix: Bifrost's vertex stage
 * stores 32-bit varyings only, bifrost_compile.c bi_emit_store_vary, and a flat load is 32-bit only, bi_emit_load_vary).
 * With the fragment side's variable marked mediump (patch-air.py air46_mesa), Panfrost does what it does for GLES:
 * the varying is kept as F16 in memory (pan_collect_varyings.c: interpolated + medium_precision), the vertex stage
 * still stores 32 bits and converts through the descriptor, and nir_lower_mediump_io (bifrost_preprocess_nir) reads
 * it at 16 bits -- except flat ones and texture coordinates (bi_fp32_varying_mask: VAR_TEX wants fp32). Arm: "32-bit
 * interpolation is half the performance of 16-bit interpolation". Metal's `half` is 16 bits on Apple's GPU too, so
 * nothing finer than what CoreAnimation asked for is lost. On with air.args "air_fp16vary=1" or the abtest token
 * "fp16vary"; "air_fp16vary=0" wins.
 */
int
sweet_air46_on(void)
{
   static int on = -1;

   if (on < 0) {
      const char *phase = getenv("SWEET_AB_PHASE");
      char text[1024] = "";
      int fd = open("/var/sweet/air.args", O_RDONLY);

      if (fd >= 0) {
         ssize_t n = read(fd, text, sizeof(text) - 1);
         text[n > 0 ? n : 0] = '\0';
         close(fd);
      }
      int v = strstr(text, "air_fp16vary=1") != NULL || (phase != NULL && strstr(phase, "fp16vary") != NULL);
      if (strstr(text, "air_fp16vary=0") != NULL)
         v = 0;
      say("air46: a fragment shader's interpolated half inputs %s (phase %s)",
          v ? "read at 16 bits, kept as F16 between the stages" : "widened to 32 bits as before", phase ? phase : "-");
      on = v;
   }
   return on;
}

static void
record_path(const struct sweet_air_cache_key *key, char *path, size_t room)
{
   char hex[41];

   _mesa_sha1_format(hex, key->sha);
   snprintf(path, room, "%s/%s.nir", cache_dir, hex);
}

/* -- air_shader_info, written and read ----------------------------------------------------------------------------- */

static void
write_str(struct blob *b, const char *s)
{
   blob_write_uint8(b, s != NULL);
   if (s != NULL)
      blob_write_string(b, s);
}

static const char *
read_str(struct blob_reader *r, void *ctx)
{
   if (!blob_read_uint8(r))
      return NULL;
   const char *s = blob_read_string(r);
   return s != NULL && !r->overrun ? ralloc_strdup(ctx, s) : NULL;
}

static void
write_info(struct blob *b, const struct air_shader_info *info)
{
   blob_write_bytes(b, info, sizeof(*info));
   write_str(b, info->entry_point);
   for (unsigned i = 0; i < info->num_resources; i++) {
      blob_write_bytes(b, &info->resources[i], sizeof(info->resources[i]));
      write_str(b, info->resources[i].name);
      write_str(b, info->resources[i].type_name);
   }
   for (unsigned i = 0; i < info->num_varyings; i++) {
      blob_write_bytes(b, &info->varyings[i], sizeof(info->varyings[i]));
      write_str(b, info->varyings[i].name);
   }
   for (unsigned i = 0; i < info->num_vertex_attributes; i++) {
      blob_write_bytes(b, &info->vertex_attributes[i], sizeof(info->vertex_attributes[i]));
      write_str(b, info->vertex_attributes[i].name);
      write_str(b, info->vertex_attributes[i].type_name);
      write_str(b, info->vertex_attributes[i].function_constant);
   }
   for (unsigned i = 0; i < info->num_notes; i++)
      write_str(b, info->notes[i]);
}

#define READ_ARRAY(field, count)                                                                    \
   do {                                                                                             \
      info->field = NULL;                                                                           \
      if (info->count > 4096)                                                                       \
         return false;                                                                              \
      if (info->count) {                                                                            \
         info->field = rzalloc_array(ctx, __typeof__(*info->field), info->count);                    \
         if (info->field == NULL)                                                                   \
            return false;                                                                           \
      }                                                                                             \
   } while (0)

static bool
read_info(struct blob_reader *r, void *ctx, struct air_shader_info *info)
{
   blob_copy_bytes(r, info, sizeof(*info));
   if (r->overrun)
      return false;
   info->entry_point = read_str(r, ctx);
   READ_ARRAY(resources, num_resources);
   for (unsigned i = 0; i < info->num_resources && !r->overrun; i++) {
      blob_copy_bytes(r, &info->resources[i], sizeof(info->resources[i]));
      info->resources[i].name = read_str(r, ctx);
      info->resources[i].type_name = read_str(r, ctx);
   }
   READ_ARRAY(varyings, num_varyings);
   for (unsigned i = 0; i < info->num_varyings && !r->overrun; i++) {
      blob_copy_bytes(r, &info->varyings[i], sizeof(info->varyings[i]));
      info->varyings[i].name = read_str(r, ctx);
   }
   READ_ARRAY(vertex_attributes, num_vertex_attributes);
   for (unsigned i = 0; i < info->num_vertex_attributes && !r->overrun; i++) {
      blob_copy_bytes(r, &info->vertex_attributes[i], sizeof(info->vertex_attributes[i]));
      info->vertex_attributes[i].name = read_str(r, ctx);
      info->vertex_attributes[i].type_name = read_str(r, ctx);
      info->vertex_attributes[i].function_constant = read_str(r, ctx);
   }
   info->notes = NULL;
   if (info->num_notes > 4096)
      return false;
   if (info->num_notes) {
      const char **notes = rzalloc_array(ctx, const char *, info->num_notes);
      if (notes == NULL)
         return false;
      for (unsigned i = 0; i < info->num_notes && !r->overrun; i++)
         notes[i] = read_str(r, ctx);
      info->notes = notes;
   }
   return !r->overrun;
}

/* -- the records ---------------------------------------------------------------------------------------------------- */

/* a record's payload, checked (header, key, length, SHA-1), in a malloc'd buffer the caller frees; NULL and *why when it
 * is not there (why NULL) or not usable (why says what; the file is removed) */
static uint8_t *
read_record(const char *path, const uint8_t key[20], size_t *payload_size, const char **why)
{
   *why = NULL;
   int fd = open(path, O_RDONLY);
   if (fd < 0)
      return NULL;
   struct stat st;
   uint8_t *data = NULL;
   if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(struct record_header) || st.st_size > (off_t)CACHE_MAX_FILE)
      *why = "its size";
   else if ((data = malloc((size_t)st.st_size)) == NULL)
      *why = "no memory";
   else if (pread(fd, data, (size_t)st.st_size, 0) != (ssize_t)st.st_size)
      *why = "a short read";
   close(fd);

   struct record_header h;
   if (*why == NULL) {
      memcpy(&h, data, sizeof(h));
      uint8_t sum[20];

      if (memcmp(h.magic, CACHE_MAGIC, 8) != 0 || h.format != CACHE_FORMAT || h.header_size != sizeof(h))
         *why = "its header";
      else if (memcmp(h.key, key, sizeof(h.key)) != 0)
         *why = "its key";
      else if (h.payload_size != (uint64_t)st.st_size - sizeof(h))
         *why = "its length";
      else {
         _mesa_sha1_compute(data + sizeof(h), (size_t)h.payload_size, sum);
         if (memcmp(sum, h.sum, sizeof(sum)) != 0)
            *why = "its checksum";
      }
   }
   if (*why != NULL) {
      free(data);
      unlink(path);
      return NULL;
   }
   memmove(data, data + sizeof(h), (size_t)h.payload_size);
   *payload_size = (size_t)h.payload_size;
   return data;
}

/* a record written whole under a temporary name and renamed: false (errno kept) when it could not be */
static bool
write_record(const char *path, const uint8_t key[20], const void *payload, size_t size)
{
   static unsigned seq;
   char tmp[300];
   struct record_header h;

   memset(&h, 0, sizeof(h));
   memcpy(h.magic, CACHE_MAGIC, 8);
   h.format = CACHE_FORMAT;
   h.header_size = sizeof(h);
   memcpy(h.key, key, sizeof(h.key));
   h.payload_size = size;
   _mesa_sha1_compute(payload, size, h.sum);

   snprintf(tmp, sizeof(tmp), "%s.%d.%u.tmp", path, getpid(), __atomic_fetch_add(&seq, 1, __ATOMIC_RELAXED));
   int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0644);
   bool ok = fd >= 0 && write(fd, &h, sizeof(h)) == (ssize_t)sizeof(h) &&
             write(fd, payload, size) == (ssize_t)size;
   if (fd >= 0)
      ok = close(fd) == 0 && ok;
   ok = ok && rename(tmp, path) == 0;
   if (!ok) {
      int e = errno;
      unlink(tmp);
      errno = e;
   }
   return ok;
}

nir_shader *
sweet_air_cache_get(const struct sweet_air_cache_key *key, void *mem_ctx, const nir_shader_compiler_options *options,
                    struct air_shader_info *info)
{
   char path[260];
   uint64_t began = now_ns();
   const char *why = NULL;
   size_t size = 0;

   if (!key->ok || !cache_read)
      return NULL;
   record_path(key, path, sizeof(path));
   uint8_t *data = read_record(path, key->sha, &size, &why);
   if (data == NULL && why == NULL) {
      __atomic_fetch_add(&n_misses, 1, __ATOMIC_RELAXED);
      return NULL;
   }

   nir_shader *nir = NULL;
   void *ctx = NULL;
   if (why == NULL) {
      struct blob_reader r;
      struct air_shader_info got;

      ctx = ralloc_context(mem_ctx);
      blob_reader_init(&r, data, size);
      if (ctx == NULL || !read_info(&r, ctx, &got))
         why = "its shader description";
      else if ((nir = nir_deserialize(ctx, options, &r)) == NULL || r.overrun || r.current != r.end)
         why = "its NIR";
      else
         *info = got;
      if (why != NULL)
         unlink(path);
   }
   free(data);
   if (why != NULL) {
      if (ctx != NULL)
         ralloc_free(ctx);
      if (__atomic_fetch_add(&n_bad, 1, __ATOMIC_RELAXED) < 8)
         say("!air32: record %s not used (%s): removed, translated again", strrchr(path, '/') + 1, why);
      return NULL;
   }
   __atomic_fetch_add(&n_hits, 1, __ATOMIC_RELAXED);
   __atomic_fetch_add(&n_hit_ns, now_ns() - began, __ATOMIC_RELAXED);
   return nir;
}

void
sweet_air_cache_put(const struct sweet_air_cache_key *key, const nir_shader *nir, const struct air_shader_info *info)
{
   char path[260];

   if (!key->ok || nir == NULL || info == NULL)
      return;
   if (__atomic_load_n(&n_stored, __ATOMIC_RELAXED) >= CACHE_MAX_STORES)
      return;
   record_path(key, path, sizeof(path));
   if (cache_read && access(path, F_OK) == 0)
      return;   /* another thread or process got there first */

   struct blob b;
   blob_init(&b);
   write_info(&b, info);
   nir_serialize(&b, nir, false);
   if (b.out_of_memory || b.size == 0 || b.size > CACHE_MAX_FILE - sizeof(struct record_header)) {
      blob_finish(&b);
      __atomic_fetch_add(&n_store_failed, 1, __ATOMIC_RELAXED);
      return;
   }
   if (!write_record(path, key->sha, b.data, b.size)) {
      if (__atomic_fetch_add(&n_store_failed, 1, __ATOMIC_RELAXED) < 4)
         say("!air32: a record could not be written to %s (errno %d)", cache_dir, errno);
   } else {
      __atomic_fetch_add(&n_stored, 1, __ATOMIC_RELAXED);
   }
   blob_finish(&b);
}

/* -- air34: what panfrost compiled, kept beside the translations ------------------------------------------------------
 *
 * With the translations read back (air32) the warm-up still took 3.0 s, 2.0 s of it panfrost compiling the two
 * variants of each pipeline ("416 shader variants compiled in 1978 ms", round 51). Mesa keeps those in its own disk
 * cache (src/gallium/drivers/panfrost/pan_disk_cache.c: key = the shader's NIR SHA-1 + the variant key, value = the
 * binary, its pan_shader_info and its sysvals); that cache is not built here (-Dshader-cache=disabled, and its identity
 * is an ELF build-id). pan_disk_cache.c is given these three calls instead (tools/air/patch-air.py, air34_mesa): the
 * same key and the same value, stored as a record like the translations. The key adds this library's LC_UUID, the
 * whole of air.args and the whole of kern.bootargs (pushubo=0, scratchregs=0 and widen16=0 change panfrost's compile),
 * so a new library or new boot arguments start the compiled half again.
 */
bool
sweet_air_blob_key(unsigned char out[20], const char *kind, const void *data, size_t size)
{
   struct mesa_sha1 ctx;
   static const char tag[] = "ios-sweet air34 compiled";
   uint32_t u;
   uint64_t q;

   pthread_once(&cache_once, cache_init);
   if (!cache_on || !blob_on || kind == NULL || data == NULL)
      return false;
   _mesa_sha1_init(&ctx);
   _mesa_sha1_update(&ctx, tag, sizeof(tag));
   u = CACHE_FORMAT;
   _mesa_sha1_update(&ctx, &u, sizeof(u));
   _mesa_sha1_update(&ctx, cache_uuid, sizeof(cache_uuid));
   _mesa_sha1_update(&ctx, kind, strlen(kind) + 1);
   q = size;
   _mesa_sha1_update(&ctx, &q, sizeof(q));
   _mesa_sha1_update(&ctx, data, size);
   q = cache_args_size;
   _mesa_sha1_update(&ctx, &q, sizeof(q));
   if (cache_args_size)
      _mesa_sha1_update(&ctx, cache_args, cache_args_size);
   _mesa_sha1_update(&ctx, boot_args, strlen(boot_args) + 1);
   _mesa_sha1_final(&ctx, out);
   return true;
}

static void
blob_path(const unsigned char key[20], const char *kind, char *path, size_t room)
{
   char hex[41];

   _mesa_sha1_format(hex, key);
   snprintf(path, room, "%s/%s.%s", cache_dir, hex, kind);
}

void *
sweet_air_blob_get(const unsigned char key[20], const char *kind, size_t *size)
{
   char path[260];
   const char *why = NULL;
   uint64_t began = now_ns();

   if (!cache_on || !blob_on || !cache_read)
      return NULL;
   blob_path(key, kind, path, sizeof(path));
   uint8_t *data = read_record(path, key, size, &why);
   if (data == NULL) {
      if (why == NULL) {
         __atomic_fetch_add(&b_misses, 1, __ATOMIC_RELAXED);
      } else if (__atomic_fetch_add(&b_bad, 1, __ATOMIC_RELAXED) < 8) {
         say("!air34: record %s not used (%s): removed, compiled again", strrchr(path, '/') + 1, why);
      }
      return NULL;
   }
   __atomic_fetch_add(&b_hits, 1, __ATOMIC_RELAXED);
   __atomic_fetch_add(&b_hit_ns, now_ns() - began, __ATOMIC_RELAXED);
   return data;
}

/* a record the caller found it could not use after all: removed, and counted */
void
sweet_air_blob_bad(const unsigned char key[20], const char *kind, const char *why)
{
   char path[260];

   if (!cache_on)
      return;
   blob_path(key, kind, path, sizeof(path));
   unlink(path);
   __atomic_fetch_sub(&b_hits, 1, __ATOMIC_RELAXED);
   if (__atomic_fetch_add(&b_bad, 1, __ATOMIC_RELAXED) < 8)
      say("!air34: record %s not used (%s): removed, compiled again", strrchr(path, '/') + 1, why);
}

void
sweet_air_blob_put(const unsigned char key[20], const char *kind, const void *data, size_t size)
{
   char path[260];

   if (!cache_on || !blob_on || data == NULL || size == 0 || size > CACHE_MAX_FILE - sizeof(struct record_header))
      return;
   if (__atomic_load_n(&b_stored_all, __ATOMIC_RELAXED) >= CACHE_MAX_STORES)
      return;
   blob_path(key, kind, path, sizeof(path));
   if (cache_read && access(path, F_OK) == 0)
      return;
   if (!write_record(path, key, data, size)) {
      if (__atomic_fetch_add(&b_store_failed, 1, __ATOMIC_RELAXED) < 4)
         say("!air34: a record could not be written to %s (errno %d)", cache_dir, errno);
   } else {
      __atomic_fetch_add(&b_stored, 1, __ATOMIC_RELAXED);
      __atomic_fetch_add(&b_stored_all, 1, __ATOMIC_RELAXED);
   }
}

/* for the "!rwm pipelines" line: the counts since the last call */
int
sweet_air_cache_said(char *out, size_t room)
{
   uint64_t hits = __atomic_exchange_n(&n_hits, 0, __ATOMIC_RELAXED);
   uint64_t misses = __atomic_exchange_n(&n_misses, 0, __ATOMIC_RELAXED);
   uint64_t stored = __atomic_exchange_n(&n_stored, 0, __ATOMIC_RELAXED);
   uint64_t bad = __atomic_load_n(&n_bad, __ATOMIC_RELAXED);
   uint64_t failed = __atomic_load_n(&n_store_failed, __ATOMIC_RELAXED);
   uint64_t ns = __atomic_exchange_n(&n_hit_ns, 0, __ATOMIC_RELAXED);

   if (!cache_on)
      return snprintf(out, room, "; cache off");
   int n = snprintf(out, room, "; cache (air32): %llu read in %llu ms, %llu not there, %llu written; %llu unusable, "
                    "%llu not written so far", (unsigned long long)hits, (unsigned long long)(ns / 1000000),
                    (unsigned long long)misses, (unsigned long long)stored, (unsigned long long)bad,
                    (unsigned long long)failed);
   if (n < 0 || (size_t)n >= room)
      return n;
   uint64_t bh = __atomic_exchange_n(&b_hits, 0, __ATOMIC_RELAXED);
   uint64_t bm = __atomic_exchange_n(&b_misses, 0, __ATOMIC_RELAXED);
   uint64_t bs = __atomic_exchange_n(&b_stored, 0, __ATOMIC_RELAXED);
   uint64_t bns = __atomic_exchange_n(&b_hit_ns, 0, __ATOMIC_RELAXED);
   if (!blob_on)
      return n + snprintf(out + n, room - (size_t)n, "; compiled (air34): off");
   return n + snprintf(out + n, room - (size_t)n, "; compiled (air34): %llu read in %llu ms, %llu not there, "
                       "%llu written; %llu unusable, %llu not written so far", (unsigned long long)bh,
                       (unsigned long long)(bns / 1000000), (unsigned long long)bm, (unsigned long long)bs,
                       (unsigned long long)__atomic_load_n(&b_bad, __ATOMIC_RELAXED),
                       (unsigned long long)__atomic_load_n(&b_store_failed, __ATOMIC_RELAXED));
}
