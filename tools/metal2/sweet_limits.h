/*
 * Metal's own table of a device's limits, _MTLDevice's instance variable _limits, filled from what the device answers
 * (ios-sweet 2026-12-24, round 90).
 *
 * The bridge answers -maxTextureWidth2D and its like, but -[_MTLDevice limits] hands out the table itself, and that stayed all zero: the
 * bridge's -initLimits is empty, on purpose, because Apple's fills it for one of Apple's GPUs. Photos reads the largest size of a
 * 2D texture there (PhotosUICore of 16.7.16: two integers at 132 and 136), makes every picture no larger than 0x0 and ends:
 * "Invalid parameter not satisfying: !PXPixelSizeAreaIsZero(roundedSize)" (rounds 88 and 89).
 *
 * A field is filled with the answer to the message of its own name, where the device has one, and only if it is zero. The names and
 * places come from the instance variable's type as the compiler wrote it: {name="maxColorAttachments"I"maxVertexAttributes"I...}.
 * Plain C, for the test on a computer.
 */
#ifndef SWEET_LIMITS_H
#define SWEET_LIMITS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef bool (*sweet_limits_ask)(void *about, const char *name, uint64_t *value);

/* how many fields were filled; -1: the type does not read as expected (nothing more is written from there on). `left` gets the names of
 * the fields that stay zero, `size` the bytes the type describes */
static int
sweet_limits_fill(uint8_t *table, size_t room, const char *type, sweet_limits_ask ask, void *about, char *left, size_t left_size, size_t *size)
{
	const char *at = strchr(type, '=');
	size_t offset = 0;
	int filled = 0;

	if (left_size > 0)
		left[0] = 0;
	*size = 0;
	if (type[0] != '{' || at == NULL)
		return -1;
	for (at++; *at != 0 && *at != '}';) {
		char name[80];
		const char *end = *at == '"' ? strchr(at + 1, '"') : NULL;

		if (end == NULL || (size_t)(end - at) > sizeof(name))
			return -1;
		memcpy(name, at + 1, (size_t)(end - at) - 1);
		name[end - at - 1] = 0;
		at = end + 1;
		const char kind = *at++;
		const size_t bytes = strchr("QqdLl", kind) && kind ? 8 : strchr("Iif", kind) && kind ? 4 : strchr("Ss", kind) && kind ? 2 :
		    strchr("BcC", kind) && kind ? 1 : 0;

		if (bytes == 0)
			return -1;
		offset = (offset + bytes - 1) / bytes * bytes;
		if (offset + bytes > room)
			return -1;
		uint64_t now = 0, value = 0;

		memcpy(&now, table + offset, bytes);              /* (little-endian) */
		if (now == 0 && kind != 'f' && kind != 'd' && ask(about, name, &value) && value != 0) {
			const uint64_t most = bytes == 8 ? UINT64_MAX : (UINT64_C(1) << (8 * bytes)) - 1;

			if (value > most)
				value = most;
			memcpy(table + offset, &value, bytes);
			filled++;
		} else if (now == 0 && left_size > 0) {
			const size_t used = strlen(left);

			(void)snprintf(left + used, left_size - used, "%s%s", used ? " " : "", name);
		}
		offset += bytes;
		*size = offset;
	}
	return filled;
}
#endif
