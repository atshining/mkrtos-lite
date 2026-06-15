/**
 * @file inttypes.h
 * @brief LittleFS 所需的 PRI* 格式宏存根
 *
 * littlefs 在 lfs_util.h 中无条件包含 <inttypes.h>，用于日志格式说明符。
 * 本项目无完整 C 标准库，提供最小存根以满足编译需求。
 *
 * 格式宏对应关系（嵌入式 ARM，sizeof(int)=4）：
 *   PRIu8/PRIx8    → unsigned char
 *   PRIu16/PRIx16   → unsigned short
 *   PRId32/PRIu32/PRIx32 → int / unsigned int
 */
#pragma once

/* 8-bit 格式说明符 */
#ifndef PRIu8
#define PRIu8 "u"
#endif
#ifndef PRIx8
#define PRIx8 "x"
#endif

/* 16-bit 格式说明符 */
#ifndef PRIu16
#define PRIu16 "u"
#endif
#ifndef PRIx16
#define PRIx16 "x"
#endif
#ifndef PRId16
#define PRId16 "d"
#endif

/* 32-bit 格式说明符 */
#ifndef PRId32
#define PRId32 "d"
#endif
#ifndef PRIu32
#define PRIu32 "u"
#endif
#ifndef PRIx32
#define PRIx32 "x"
#endif

/* 64-bit 格式说明符（若工具链支持 long long） */
#ifndef PRId64
#define PRId64 "lld"
#endif
#ifndef PRIu64
#define PRIu64 "llu"
#endif
#ifndef PRIx64
#define PRIx64 "llx"
#endif
