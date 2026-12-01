// MSVC intrinsics zstdgpu_structs.h uses on the CPU path, mapped to clang builtins (Linux build only).
#pragma once
#include <stdint.h>
#include <string.h>
static inline unsigned char _BitScanReverse(unsigned long* i, unsigned long v) { if (!v) return 0; *i = 31 - __builtin_clz((uint32_t)v); return 1; }
static inline unsigned char _BitScanForward(unsigned long* i, unsigned long v) { if (!v) return 0; *i = __builtin_ctz((uint32_t)v); return 1; }
static inline unsigned char _BitScanReverse64(unsigned long* i, uint64_t v) { if (!v) return 0; *i = 63 - __builtin_clzll(v); return 1; }
static inline unsigned char _BitScanForward64(unsigned long* i, uint64_t v) { if (!v) return 0; *i = __builtin_ctzll(v); return 1; }
static inline unsigned int __popcnt(unsigned int v) { return __builtin_popcount(v); }
