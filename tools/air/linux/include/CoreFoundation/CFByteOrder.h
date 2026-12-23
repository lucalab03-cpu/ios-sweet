/* Mesa's byte swaps on Darwin, for the build on Linux (build.sh): Apple's header is not there. */
#ifndef SWEET_CFBYTEORDER_H
#define SWEET_CFBYTEORDER_H
#include <stdint.h>

static inline uint16_t CFSwapInt16(uint16_t v) { return __builtin_bswap16(v); }
static inline uint32_t CFSwapInt32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint64_t CFSwapInt64(uint64_t v) { return __builtin_bswap64(v); }
#endif
