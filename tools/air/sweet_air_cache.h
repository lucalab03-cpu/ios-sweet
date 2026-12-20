/*
 * air32 (ios-sweet): the AIR -> NIR translations kept on disk between boots (sweet_air_cache.c says how and why).
 * Used by air_metal.c's rwa_render_create (tools/air/patch-air.py, air32_mesa): the key first, then a record looked
 * up; only when there is none the module is translated as before, and the result stored.
 */
#ifndef SWEET_AIR_CACHE_H
#define SWEET_AIR_CACHE_H

#include <stddef.h>
#include <stdint.h>

struct air_shader_info;
struct rwa_constant;
typedef struct nir_shader nir_shader;
typedef struct nir_shader_compiler_options nir_shader_compiler_options;

struct sweet_air_cache_key {
   unsigned char sha[20];
   int ok;                     /* 0: the cache is off, nothing is looked up or stored */
};

void sweet_air_cache_key(struct sweet_air_cache_key *key, char stage, const void *bitcode, size_t size,
                         const char *entry, const struct rwa_constant *given, unsigned given_count);
nir_shader *sweet_air_cache_get(const struct sweet_air_cache_key *key, void *mem_ctx,
                                const nir_shader_compiler_options *options, struct air_shader_info *info);
void sweet_air_cache_put(const struct sweet_air_cache_key *key, const nir_shader *nir,
                         const struct air_shader_info *info);
int sweet_air_cache_said(char *out, size_t room);

/* air46: interpolated half inputs of fragment shaders read at 16 bits (air.args air_fp16vary=1 / token fp16vary) */
int sweet_air46_on(void);

/* air34: what panfrost compiled, kept beside the translations (pan_disk_cache.c calls these; sweet_air_cache.c says
 * why). The key is false when the cache is off; get gives a malloc'd payload or NULL. */
#include <stdbool.h>
bool sweet_air_blob_key(unsigned char out[20], const char *kind, const void *data, size_t size);
void *sweet_air_blob_get(const unsigned char key[20], const char *kind, size_t *size);
void sweet_air_blob_put(const unsigned char key[20], const char *kind, const void *data, size_t size);
void sweet_air_blob_bad(const unsigned char key[20], const char *kind, const char *why);

#endif
