/**
 * @file mk_service.h
 * @brief HardTree 基础宏工具 — 移植自 mr-library mr_service.h
 *
 * 提供设备树宏系统所需的核心预处理器工具：
 * MR_CAT / MR_CAT_SEP / MR_STR / MR_DE_BRACKET / MR_MACRO_IF / MR_MACRO_IS_USED
 *
 * @copyright (c) 2024-2026, MacRsh (original)
 *          (c) 2026, mkrtos-lite (adaptation)
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_SERVICE_H__
#define __MK_SERVICE_H__

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @addtogroup MK_HardTree_Service
 * @{
 */

/* ================================================================
 * 可变参数数量 (0-63)
 * ================================================================ */

#define MK_VA_ARGS_NUM(...)                                                    \
    __MK_VA_ARGS_NUM(, ##__VA_ARGS__, 63, 62, 61, 60, 59, 58, 57, 56, 55, 54, \
                     53, 52, 51, 50, 49, 48, 47, 46, 45, 44, 43, 42, 41, 40,  \
                     39, 38, 37, 36, 35, 34, 33, 32, 31, 30, 29, 28, 27, 26,  \
                     25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12,  \
                     11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define __MK_VA_ARGS_NUM(                                                      \
    _0, _1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16,\
    _17, _18, _19, _20, _21, _22, _23, _24, _25, _26, _27, _28, _29, _30, _31,\
    _32, _33, _34, _35, _36, _37, _38, _39, _40, _41, _42, _43, _44, _45, _46,\
    _47, _48, _49, _50, _51, _52, _53, _54, _55, _56, _57, _58, _59, _60, _61,\
    _62, _63, _n, ...)                                                         \
    _n

/* ================================================================
 * 字符串化
 * ================================================================ */

#define MK_STR(_s)                      __MK_STR_IMPL(_s)
#define __MK_STR_IMPL(_s)               #_s

/* ================================================================
 * Token 拼接 (支持 2-15 个参数)
 * ================================================================ */

#define MK_CAT(...)                                                            \
    __MK_CAT(__MK_CAT_, MK_VA_ARGS_NUM(__VA_ARGS__))(__VA_ARGS__)
#define __MK_CAT_IMPL(_a, ...)          _a##__VA_ARGS__
#define __MK_CAT(_a, ...)               __MK_CAT_IMPL(_a, __VA_ARGS__)
#define __MK_CAT_0(_a, ...)
#define __MK_CAT_1(_a, ...)             _a
#define __MK_CAT_2(_a, ...)             __MK_CAT(_a, __MK_CAT_1(__VA_ARGS__))
#define __MK_CAT_3(_a, ...)             __MK_CAT(_a, __MK_CAT_2(__VA_ARGS__))
#define __MK_CAT_4(_a, ...)             __MK_CAT(_a, __MK_CAT_3(__VA_ARGS__))
#define __MK_CAT_5(_a, ...)             __MK_CAT(_a, __MK_CAT_4(__VA_ARGS__))
#define __MK_CAT_6(_a, ...)             __MK_CAT(_a, __MK_CAT_5(__VA_ARGS__))
#define __MK_CAT_7(_a, ...)             __MK_CAT(_a, __MK_CAT_6(__VA_ARGS__))
#define __MK_CAT_8(_a, ...)             __MK_CAT(_a, __MK_CAT_7(__VA_ARGS__))
#define __MK_CAT_9(_a, ...)             __MK_CAT(_a, __MK_CAT_8(__VA_ARGS__))
#define __MK_CAT_10(_a, ...)            __MK_CAT(_a, __MK_CAT_9(__VA_ARGS__))
#define __MK_CAT_11(_a, ...)            __MK_CAT(_a, __MK_CAT_10(__VA_ARGS__))
#define __MK_CAT_12(_a, ...)            __MK_CAT(_a, __MK_CAT_11(__VA_ARGS__))
#define __MK_CAT_13(_a, ...)            __MK_CAT(_a, __MK_CAT_12(__VA_ARGS__))
#define __MK_CAT_14(_a, ...)            __MK_CAT(_a, __MK_CAT_13(__VA_ARGS__))
#define __MK_CAT_15(_a, ...)            __MK_CAT(_a, __MK_CAT_14(__VA_ARGS__))

/* ================================================================
 * 带分隔符的 Token 拼接 (支持 2-15 个参数)
 * ================================================================ */

#define MK_CAT_SEP(_s, ...)                                                    \
    MK_CAT(__MK_CAT_SEP_, MK_VA_ARGS_NUM(__VA_ARGS__))(_s, ##__VA_ARGS__)
#define __MK_CAT_SEP_0(_s, _a, ...)
#define __MK_CAT_SEP_1(_s, _a, ...)     MK_CAT(_s, _a)
#define __MK_CAT_SEP_2(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_1(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_3(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_2(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_4(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_3(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_5(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_4(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_6(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_5(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_7(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_6(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_8(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_7(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_9(_s, _a, ...)                                            \
    MK_CAT(_s, _a, __MK_CAT_SEP_8(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_10(_s, _a, ...)                                           \
    MK_CAT(_s, _a, __MK_CAT_SEP_9(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_11(_s, _a, ...)                                           \
    MK_CAT(_s, _a, __MK_CAT_SEP_10(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_12(_s, _a, ...)                                           \
    MK_CAT(_s, _a, __MK_CAT_SEP_11(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_13(_s, _a, ...)                                           \
    MK_CAT(_s, _a, __MK_CAT_SEP_12(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_14(_s, _a, ...)                                           \
    MK_CAT(_s, _a, __MK_CAT_SEP_13(_s, ##__VA_ARGS__))
#define __MK_CAT_SEP_15(_s, _a, ...)                                           \
    MK_CAT(_s, _a, __MK_CAT_SEP_14(_s, ##__VA_ARGS__))

/* ================================================================
 * 编译时条件选择
 *
 * 注意: MK_DE_BRACKET 必须在 MK_MACRO_IF 之前定义
 * 用法: MK_MACRO_IF(cond, (true_expr), (false_expr))
 * cond 必须为 0 或 1
 * ================================================================ */

#define MK_DE_BRACKET(...)              __VA_ARGS__

#define MK_MACRO_IF(_c, _if, _else)                                            \
    __MK_MACRO_IF(MK_CAT(__MK_MACRO_IF_TRUE, _c), _if, _else)
#define __MK_MACRO_IF_IMPL(_c, _e, ...) MK_DE_BRACKET _e
#define __MK_MACRO_IF_TRUE1             __MK_COND_TRUE1,
#define __MK_MACRO_IF(_c, _if, _else)   __MK_MACRO_IF_IMPL(_c _if, _else)

/* ================================================================
 * 宏是否已定义（值为 1）
 * ================================================================ */

#define MK_MACRO_IS_USED(_m)            MK_MACRO_IF(_m, (1), (0))

/** @} */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __MK_SERVICE_H__ */
