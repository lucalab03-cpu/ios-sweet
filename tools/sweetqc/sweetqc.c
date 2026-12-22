/*
 * sweetqc: the phone's own QuartzCore as it is mapped, written as text for the fetch (2026-12-22, round 80).
 *
 *   sweetqc OUT_PREFIX [IMAGE...]
 *
 * Why: most late frames are CoreAnimation's CPU part and the GPU's one after the other, and CoreAnimation starts most of
 * those frames right after the frame before is done (air39, rounds 78-79). When it draws a frame ahead ("triple
 * buffering", its switches CA_LOG_TRIPLE_BUFFERING / CA_FORCE_DOUBLE_BUFFERING) is decided in its own code; this copies
 * that code out so it can be read. The files stay on the phone and in the fetch: never in git or in a CI artifact.
 *
 * Each IMAGE (default QuartzCore and IOMobileFramebuffer; a path under /System/Library) is found in this process, which
 * maps the same shared cache as every other. OUT_PREFIX-NAME-info.txt: its sections (unslid address, size) and the
 * functions outside it that its code branches to, by name. OUT_PREFIX-NAME-NN.txt: its sections in that order, each
 * zlib-compressed, in base64 lines; a file is at most ~690 KB (the fetch keeps the last 1 MB of a file). A name that has
 * its info file already is left alone, so only the first boot pays for it.
 */
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

extern const void *_dyld_get_shared_cache_range(size_t *length);

#define FILE_LINES 9000                 /* of 76 characters and a newline: 693 KB */
#define MAX_TARGETS 8192

static uint64_t slide;
static size_t cache_length;
static const uint8_t *cache;

struct writer {
	char prefix[512];
	FILE *file;
	unsigned number, lines;
	int failed;
};

static void
put_line(struct writer *w, const char *text)
{
	if (w->file == NULL || w->lines >= FILE_LINES) {
		char path[560];

		if (w->file != NULL && fclose(w->file) != 0) {
			w->failed = 1;
		}
		snprintf(path, sizeof(path), "%s-%02u.txt", w->prefix, w->number++);
		w->file = fopen(path, "w");
		w->lines = 0;
		if (w->file == NULL) {
			w->failed = 1;
			return;
		}
	}
	if (fprintf(w->file, "%s\n", text) < 0) {
		w->failed = 1;
	}
	w->lines++;
}

static void
put_base64(struct writer *w, const uint8_t *bytes, size_t size)
{
	static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char line[80];
	unsigned n = 0;

	for (size_t i = 0; i < size; i += 3) {
		const size_t left = size - i;
		const uint32_t v = (uint32_t)bytes[i] << 16 | (left > 1 ? (uint32_t)bytes[i + 1] << 8 : 0) |
		    (left > 2 ? bytes[i + 2] : 0);

		line[n++] = digits[v >> 18 & 63];
		line[n++] = digits[v >> 12 & 63];
		line[n++] = left > 1 ? digits[v >> 6 & 63] : '=';
		line[n++] = left > 2 ? digits[v & 63] : '=';
		if (n == 76) {
			line[n] = 0;
			put_line(w, line);
			n = 0;
		}
	}
	if (n != 0) {
		line[n] = 0;
		put_line(w, line);
	}
}

/* a section, copied by the kernel (an unreadable page is an error here, not a crash), compressed and written */
static size_t
put_section(struct writer *w, const char *name, uint64_t address, size_t size)
{
	uint8_t *copy = malloc(size);
	uLongf packed_size = compressBound((uLong)size);
	uint8_t *packed = malloc(packed_size);
	vm_size_t got = 0;
	char line[200];
	size_t written = 0;

	if (copy != NULL && packed != NULL &&
	    vm_read_overwrite(mach_task_self(), (vm_address_t)address, size, (vm_address_t)copy, &got) == KERN_SUCCESS &&
	    got == size && compress2(packed, &packed_size, copy, (uLong)size, 9) == Z_OK) {
		snprintf(line, sizeof(line), "## %s %#llx %zu %lu", name, (unsigned long long)(address - slide), size,
		    (unsigned long)packed_size);
		put_line(w, line);
		put_base64(w, packed, packed_size);
		written = packed_size;
	} else {
		snprintf(line, sizeof(line), "## %s %#llx %zu unreadable", name, (unsigned long long)(address - slide), size);
		put_line(w, line);
	}
	free(copy);
	free(packed);
	return written;
}

static int
in_cache(uint64_t address, size_t size)
{
	const uint64_t base = (uint64_t)(uintptr_t)cache;

	return address >= base && size <= cache_length && address - base <= cache_length - size;
}

/* a branch island (adrp x16; add x16, x16, #n; br x16): where it goes; anything else: the address itself */
static uint64_t
through_island(uint64_t address)
{
	uint32_t code[3];

	if (!in_cache(address, sizeof(code))) {
		return address;
	}
	memcpy(code, (const void *)(uintptr_t)address, sizeof(code));
	if ((code[0] & 0x9f00001f) != 0x90000010 || (code[1] & 0xffc003ff) != 0x91000210 || code[2] != 0xd61f0200) {
		return address;
	}
	const uint32_t field = (code[0] >> 5 & 0x7ffff) << 2 | (code[0] >> 29 & 3);
	const int64_t pages = (int64_t)(int32_t)(field << 11) >> 11;

	return (address & ~0xfffull) + (uint64_t)(pages * 4096) + (code[1] >> 10 & 0xfff);
}

static int
compare(const void *a, const void *b)
{
	const uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

	return x < y ? -1 : x > y;
}

/* the functions outside [text, text + size) that its code branches to, one line each, by name */
static void
put_targets(FILE *info, uint64_t text, size_t size)
{
	static uint64_t targets[MAX_TARGETS * 8];
	size_t count = 0, unique = 0;

	for (size_t at = 0; at + 4 <= size; at += 4) {
		uint32_t code;

		memcpy(&code, (const void *)(uintptr_t)(text + at), sizeof(code));
		if ((code & 0x7c000000) != 0x14000000) {
			continue;               /* neither b nor bl */
		}
		const uint64_t to = text + at + (uint64_t)((int64_t)(int32_t)(code << 6) >> 4);

		if (to >= text && to < text + size) {
			continue;
		}
		targets[count++] = to;
		if (count == sizeof(targets) / sizeof(targets[0])) {
			qsort(targets, count, sizeof(targets[0]), compare);
			unique = 0;
			for (size_t i = 0; i < count; i++) {
				if (i == 0 || targets[i] != targets[unique - 1]) {
					targets[unique++] = targets[i];
				}
			}
			count = unique;
			if (count > MAX_TARGETS * 7) {
				fprintf(info, "# too many targets, the rest left out\n");
				break;
			}
		}
	}
	qsort(targets, count, sizeof(targets[0]), compare);
	for (size_t i = 0; i < count; i++) {
		Dl_info found;
		uint64_t real;

		if (i != 0 && targets[i] == targets[i - 1]) {
			continue;
		}
		real = through_island(targets[i]);
		memset(&found, 0, sizeof(found));
		if (dladdr((const void *)(uintptr_t)real, &found) != 0 && found.dli_sname != NULL) {
			const char *image = found.dli_fname != NULL ? strrchr(found.dli_fname, '/') : NULL;

			fprintf(info, "t %#llx %s+%#llx (%s)\n", (unsigned long long)(targets[i] - slide), found.dli_sname,
			    (unsigned long long)(real - (uint64_t)(uintptr_t)found.dli_saddr), image != NULL ? image + 1 : "?");
		} else {
			fprintf(info, "t %#llx %#llx\n", (unsigned long long)(targets[i] - slide),
			    (unsigned long long)(real - slide));
		}
	}
}

static const struct mach_header_64 *
image_of(const char *path)
{
	(void)dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
	for (uint32_t i = 0; i < _dyld_image_count(); i++) {
		const char *name = _dyld_get_image_name(i);

		if (name != NULL && strcmp(name, path) == 0) {
			return (const struct mach_header_64 *)_dyld_get_image_header(i);
		}
	}
	return NULL;
}

static int
dump_image(const char *prefix, const char *path)
{
	const char *slash = strrchr(path, '/'), *name = slash != NULL ? slash + 1 : path;
	const struct mach_header_64 *header = image_of(path);
	char info_path[560], part_path[570];
	struct writer w = { .number = 0 };
	size_t packed = 0, whole = 0;
	struct stat st;
	FILE *info;

	snprintf(info_path, sizeof(info_path), "%s-%s-info.txt", prefix, name);
	if (stat(info_path, &st) == 0) {
		printf("sweetqc: %s is there already\n", info_path);
		return 0;
	}
	if (header == NULL || header->magic != MH_MAGIC_64) {
		printf("sweetqc: %s is not in this process\n", path);
		return 1;
	}
	/* under another name until it is whole: a boot cut short does not leave a half one that later boots skip */
	snprintf(part_path, sizeof(part_path), "%s.part", info_path);
	if ((info = fopen(part_path, "w")) == NULL) {
		perror(part_path);
		return 1;
	}
	snprintf(w.prefix, sizeof(w.prefix), "%s-%s", prefix, name);
	fprintf(info, "sweetqc 1: %s, header unslid %#llx, slide %#llx\n", path,
	    (unsigned long long)((uint64_t)(uintptr_t)header - slide), (unsigned long long)slide);

	const uint8_t *at = (const uint8_t *)(header + 1), *end = at + header->sizeofcmds;

	for (uint32_t i = 0; i < header->ncmds && at + sizeof(struct load_command) <= end; i++) {
		const struct load_command *command = (const struct load_command *)at;

		if (command->cmdsize < sizeof(*command) || command->cmdsize > (size_t)(end - at)) {
			break;
		}
		if (command->cmd == LC_SEGMENT_64) {
			const struct segment_command_64 *segment = (const struct segment_command_64 *)at;
			const struct section_64 *section = (const struct section_64 *)(segment + 1);

			for (uint32_t s = 0; s < segment->nsects; s++, section++) {
				const uint64_t address = section->addr + slide;
				const uint32_t type = section->flags & SECTION_TYPE;
				char what[40];

				snprintf(what, sizeof(what), "%.16s,%.16s", section->segname, section->sectname);
				fprintf(info, "s %s %#llx %llu\n", what, (unsigned long long)section->addr,
				    (unsigned long long)section->size);
				if (section->size == 0 || section->size > (64u << 20) || type == S_ZEROFILL ||
				    type == S_THREAD_LOCAL_ZEROFILL) {
					continue;
				}
				const size_t took = put_section(&w, what, address, (size_t)section->size);

				packed += took;
				whole += took != 0 ? (size_t)section->size : 0;
				if (took != 0 && strcmp(what, "__TEXT,__text") == 0) {
					put_targets(info, address, (size_t)section->size);
				}
			}
		}
		at += command->cmdsize;
	}
	if (w.file != NULL && fclose(w.file) != 0) {
		w.failed = 1;
	}
	fprintf(info, "sweetqc: %zu bytes, %zu packed, %u files%s\n", whole, packed, w.number, w.failed ? ", NOT WHOLE" : "");
	printf("sweetqc: %s: %zu bytes, %zu packed, %u files%s\n", name, whole, packed, w.number, w.failed ? ", NOT WHOLE" : "");
	if (fclose(info) != 0 || w.failed || rename(part_path, info_path) != 0) {
		return 1;
	}
	return 0;
}

int
main(int argc, char **argv)
{
	static const char *const usual[] = {
		"/System/Library/Frameworks/QuartzCore.framework/QuartzCore",
		"/System/Library/PrivateFrameworks/IOMobileFramebuffer.framework/IOMobileFramebuffer",
	};
	uint32_t mapping_offset;
	uint64_t base;
	int failed = 0;

	if (argc < 2) {
		fprintf(stderr, "usage: sweetqc OUT_PREFIX [IMAGE...]\n");
		return 2;
	}
	cache = _dyld_get_shared_cache_range(&cache_length);
	if (cache == NULL || cache_length == 0) {
		fprintf(stderr, "sweetqc: no shared cache in this process\n");
		return 1;
	}
	/* the cache's own first mapping says where it would be with no slide (as in sweetsym) */
	memcpy(&mapping_offset, cache + 0x10, sizeof(mapping_offset));
	memcpy(&base, cache + mapping_offset, sizeof(base));
	slide = (uint64_t)(uintptr_t)cache - base;
	if (argc == 2) {
		for (size_t i = 0; i < sizeof(usual) / sizeof(usual[0]); i++) {
			failed |= dump_image(argv[1], usual[i]);
		}
	}
	for (int i = 2; i < argc; i++) {
		failed |= dump_image(argv[1], argv[i]);
	}
	return failed;
}
