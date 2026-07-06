/**
 * @file cc.h
 * @brief lwIP compiler/platform abstraction for MKRTOS-Lite (Cortex-M3)
 *
 * Maps lwIP's arch/cc.h requirements to ARM Cortex-M3 + GCC toolchain.
 * Reference: lwIP sys_arch.txt documentation.
 */

#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <types.h>

/* ---- ctype macros (no <ctype.h> in -nostdinc) ---- */
#define isdigit(c)  ((c) >= '0' && (c) <= '9')
#define isxdigit(c) (((c) >= '0' && (c) <= '9') || ((c) >= 'a' && (c) <= 'f') || ((c) >= 'A' && (c) <= 'F'))
#define isspace(c)  ((c) == ' ' || (c) == '\t' || (c) == '\n' || (c) == '\r')

/* ---- Basic type mappings ---- */
typedef uint8_t   u8_t;
typedef int8_t    s8_t;
typedef uint16_t  u16_t;
typedef int16_t   s16_t;
typedef uint32_t  u32_t;
typedef int32_t   s32_t;
typedef uintptr_t mem_ptr_t;

/* ---- Endianness (Cortex-M3 is little-endian) ---- */
#define BYTE_ORDER  LITTLE_ENDIAN

/* ---- Structure packing ---- */
#define PACK_STRUCT_BEGIN  _Pragma("pack(push, 1)")
#define PACK_STRUCT_STRUCT __attribute__((__packed__))
#define PACK_STRUCT_END    _Pragma("pack(pop)")

/* ---- Platform diagnostics ---- */
#include <printk.h>
#define LWIP_PLATFORM_DIAG(x)   do { mk_printk x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { /* silent */ } while (0)

/* ---- Random number (simple LCG for TCP ISN) ---- */
#include <timer.h>
#define LWIP_RAND()  ((u32_t)(mk_time_now_ns() & 0xFFFFFFFF))

/* ---- No standard inttypes.h ---- */
#define LWIP_NO_STDINT_H    0
#define LWIP_NO_INTTYPES_H  1

/* ---- Format macros (replacing inttypes.h) ---- */
#define PRId16 "hd"
#define PRIu16 "hu"
#define PRIx16 "hx"
#define PRId32 "ld"
#define PRIu32 "lu"
#define PRIx32 "lx"
#define PRIuPTR "lu"
#define PRIxPTR "lx"

/* S16_F, X32_F, SZT_F, U16_F, U32_F: defined before arch.h uses them */
#define S16_F  PRId16
#define U16_F  PRIu16
#define X16_F  PRIx16
#define S32_F  PRId32
#define U32_F  PRIu32
#define X32_F  PRIx32
#define SZT_F  PRIuPTR

/* ---- Missing types (no system headers in embedded) ---- */
/* ptrdiff_t is needed by lwIP's LWIP_CONST_CAST macro */
#ifndef _PTRDIFF_T_DEFINED
typedef long ptrdiff_t;
#define _PTRDIFF_T_DEFINED
#endif

/* ---- Prevent lwIP from trying to include <unistd.h> or define ssize_t ---- */
/* ssize_t is provided by <types.h> included above */
#define SSIZE_MAX 2147483647
#define LWIP_NO_UNISTD_H 1

/* ---- Additional format macros needed by lwIP ---- */
#define X8_F  "02x"
#define S8_F  "d"
#define U8_F  "u"
