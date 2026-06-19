/**
 * @file locale_impl.h
 * @brief 最小化 locale 实现桩
 *
 * 嵌入式环境不需要 locale 支持.
 * 为 ctype 库中的 locale 依赖提供空实现.
 */

#pragma once

#include <features.h>
#include <locale.h>

/* 最小化 locale 结构 (ctype 内部使用) */
struct __locale_map {
    const void *map;
    size_t map_size;
};

struct __locale_struct {
    const struct __locale_map *cat[6];
};

#define C_LOCALE ((locale_t)0)
#define UTF8_LOCALE ((locale_t)0)

/* 表格指针 (ctype 使用) */
extern hidden const unsigned short **__ctype_b_loc(void);
extern hidden const int **__ctype_tolower_loc(void);
extern hidden const int **__ctype_toupper_loc(void);

/* locale 相关的桩函数 */
static inline locale_t uselocale(locale_t new) { return 0; }
static inline locale_t freelocale(locale_t loc) { return 0; }
static inline locale_t newlocale(int mask, const char *name, locale_t base) { return 0; }
static inline locale_t duplocale(locale_t loc) { return 0; }
