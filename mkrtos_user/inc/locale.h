/**
 * @file locale.h
 * @brief 最小化 locale 支持 (嵌入式环境桩)
 *
 * 为 ctype 库的 locale 相关函数提供类型定义.
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* locale_t 类型桩 — 嵌入式环境不实现 locale */
typedef void *locale_t;

#define LC_CTYPE    0
#define LC_NUMERIC  1
#define LC_TIME     2
#define LC_COLLATE  3
#define LC_MONETARY 4
#define LC_MESSAGES 5
#define LC_ALL      6

#ifdef __cplusplus
}
#endif
