/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef US144_TYPES_H
#define US144_TYPES_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#ifndef uint8_t
typedef u8 uint8_t;
typedef u16 uint16_t;
typedef u32 uint32_t;
typedef s32 int32_t;
typedef u64 uint64_t;
#endif
#else
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#endif

#endif /* US144_TYPES_H */
