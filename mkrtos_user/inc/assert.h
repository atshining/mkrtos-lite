/**
 * @file assert.h
 * @brief C 标准断言宏
 *
 * 嵌入式环境中, assert 失败后进入死循环 (可在此加 BKPT 方便调试).
 */

#pragma once

#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#ifdef __cplusplus
extern "C" {
#endif

void __assert_fail(const char *expr, const char *file, int line, const char *func);

#ifdef __cplusplus
}
#endif

#define assert(expr) ((expr) ? (void)0 : \
    __assert_fail(#expr, __FILE__, __LINE__, __func__))
#endif
