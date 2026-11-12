/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HG1_OPTICS_BACKEND_COMPAT_H
#define HG1_OPTICS_BACKEND_COMPAT_H
#include "hg1_optics_backend.h"
#ifdef __KERNEL__
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/string.h>
#ifndef UINT32_MAX
#define UINT32_MAX U32_MAX
#endif
#else
#include <errno.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define BIT(n) (1U << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min(a,b) ((a) < (b) ? (a) : (b))
#define max(a,b) ((a) > (b) ? (a) : (b))
#define clamp_val(v,l,h) ((v) < (l) ? (l) : (v) > (h) ? (h) : (v))
#define __ffs(x) __builtin_ctz((unsigned)(x))
static inline u64 div_u64(u64 numerator, u32 denominator)
{ return numerator / denominator; }
#endif
struct hg1_optics_map { struct hg1_optics_bus bus; int error; };
int hg1_map_read(struct hg1_optics_map *, unsigned, unsigned *);
int hg1_map_write(struct hg1_optics_map *, unsigned, unsigned);
int hg1_map_write_bits(struct hg1_optics_map *, unsigned, unsigned, unsigned);
#endif
