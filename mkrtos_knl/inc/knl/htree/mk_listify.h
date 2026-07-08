/**
 * @file mk_listify.h
 * @brief HardTree LISTIFY 宏 — 编译时循环展开
 *
 * 移植自 mr-library mr_listify.h，支持 0-48 项展开。
 * MK_LISTIFY(N, sep, fn, ...) 展开为 fn(0,...) sep fn(1,...) ... fn(N-1,...)
 * MK_LISTIFY_NEST 版本额外传递 node 和 prop 参数给 fn。
 *
 * @copyright (c) 2024-2026, MacRsh (original)
 *          (c) 2026, mkrtos-lite (adaptation)
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_LISTIFY_H__
#define __MK_LISTIFY_H__

#include "mk_service.h"

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @addtogroup MK_HardTree_Listify
 * @{
 */

/**
 * @brief 生成 N 次函数调用序列
 *
 * @param _n 序列数量
 * @param _s 分隔符 (如 (;) 或 (, ))
 * @param _f 要调用的函数/宏, 签名: fn(i, ...) 其中 i 是索引
 * @param ... 传给 _f 的额外参数
 */
#define MK_LISTIFY(_n, _s, _f, ...)                                            \
    MK_CAT(__MK_LISTIFY_, _n)(_s, _f, ##__VA_ARGS__)
#define __MK_LISTIFY_0(_s, _f, ...)
#define __MK_LISTIFY_1(_s, _f, ...)     _f(0, ##__VA_ARGS__)
#define __MK_LISTIFY_2(_s, _f, ...)                                   \
    __MK_LISTIFY_1(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(1, ##__VA_ARGS__)
#define __MK_LISTIFY_3(_s, _f, ...)                                   \
    __MK_LISTIFY_2(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(2, ##__VA_ARGS__)
#define __MK_LISTIFY_4(_s, _f, ...)                                   \
    __MK_LISTIFY_3(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(3, ##__VA_ARGS__)
#define __MK_LISTIFY_5(_s, _f, ...)                                   \
    __MK_LISTIFY_4(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(4, ##__VA_ARGS__)
#define __MK_LISTIFY_6(_s, _f, ...)                                   \
    __MK_LISTIFY_5(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(5, ##__VA_ARGS__)
#define __MK_LISTIFY_7(_s, _f, ...)                                   \
    __MK_LISTIFY_6(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(6, ##__VA_ARGS__)
#define __MK_LISTIFY_8(_s, _f, ...)                                   \
    __MK_LISTIFY_7(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(7, ##__VA_ARGS__)
#define __MK_LISTIFY_9(_s, _f, ...)                                   \
    __MK_LISTIFY_8(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(8, ##__VA_ARGS__)
#define __MK_LISTIFY_10(_s, _f, ...)                                   \
    __MK_LISTIFY_9(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(9, ##__VA_ARGS__)
#define __MK_LISTIFY_11(_s, _f, ...)                                   \
    __MK_LISTIFY_10(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(10, ##__VA_ARGS__)
#define __MK_LISTIFY_12(_s, _f, ...)                                   \
    __MK_LISTIFY_11(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(11, ##__VA_ARGS__)
#define __MK_LISTIFY_13(_s, _f, ...)                                   \
    __MK_LISTIFY_12(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(12, ##__VA_ARGS__)
#define __MK_LISTIFY_14(_s, _f, ...)                                   \
    __MK_LISTIFY_13(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(13, ##__VA_ARGS__)
#define __MK_LISTIFY_15(_s, _f, ...)                                   \
    __MK_LISTIFY_14(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(14, ##__VA_ARGS__)
#define __MK_LISTIFY_16(_s, _f, ...)                                   \
    __MK_LISTIFY_15(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(15, ##__VA_ARGS__)
#define __MK_LISTIFY_17(_s, _f, ...)                                   \
    __MK_LISTIFY_16(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(16, ##__VA_ARGS__)
#define __MK_LISTIFY_18(_s, _f, ...)                                   \
    __MK_LISTIFY_17(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(17, ##__VA_ARGS__)
#define __MK_LISTIFY_19(_s, _f, ...)                                   \
    __MK_LISTIFY_18(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(18, ##__VA_ARGS__)
#define __MK_LISTIFY_20(_s, _f, ...)                                   \
    __MK_LISTIFY_19(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(19, ##__VA_ARGS__)
#define __MK_LISTIFY_21(_s, _f, ...)                                   \
    __MK_LISTIFY_20(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(20, ##__VA_ARGS__)
#define __MK_LISTIFY_22(_s, _f, ...)                                   \
    __MK_LISTIFY_21(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(21, ##__VA_ARGS__)
#define __MK_LISTIFY_23(_s, _f, ...)                                   \
    __MK_LISTIFY_22(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(22, ##__VA_ARGS__)
#define __MK_LISTIFY_24(_s, _f, ...)                                   \
    __MK_LISTIFY_23(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(23, ##__VA_ARGS__)
#define __MK_LISTIFY_25(_s, _f, ...)                                   \
    __MK_LISTIFY_24(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(24, ##__VA_ARGS__)
#define __MK_LISTIFY_26(_s, _f, ...)                                   \
    __MK_LISTIFY_25(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(25, ##__VA_ARGS__)
#define __MK_LISTIFY_27(_s, _f, ...)                                   \
    __MK_LISTIFY_26(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(26, ##__VA_ARGS__)
#define __MK_LISTIFY_28(_s, _f, ...)                                   \
    __MK_LISTIFY_27(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(27, ##__VA_ARGS__)
#define __MK_LISTIFY_29(_s, _f, ...)                                   \
    __MK_LISTIFY_28(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(28, ##__VA_ARGS__)
#define __MK_LISTIFY_30(_s, _f, ...)                                   \
    __MK_LISTIFY_29(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(29, ##__VA_ARGS__)
#define __MK_LISTIFY_31(_s, _f, ...)                                   \
    __MK_LISTIFY_30(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(30, ##__VA_ARGS__)
#define __MK_LISTIFY_32(_s, _f, ...)                                   \
    __MK_LISTIFY_31(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(31, ##__VA_ARGS__)
#define __MK_LISTIFY_33(_s, _f, ...)                                   \
    __MK_LISTIFY_32(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(32, ##__VA_ARGS__)
#define __MK_LISTIFY_34(_s, _f, ...)                                   \
    __MK_LISTIFY_33(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(33, ##__VA_ARGS__)
#define __MK_LISTIFY_35(_s, _f, ...)                                   \
    __MK_LISTIFY_34(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(34, ##__VA_ARGS__)
#define __MK_LISTIFY_36(_s, _f, ...)                                   \
    __MK_LISTIFY_35(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(35, ##__VA_ARGS__)
#define __MK_LISTIFY_37(_s, _f, ...)                                   \
    __MK_LISTIFY_36(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(36, ##__VA_ARGS__)
#define __MK_LISTIFY_38(_s, _f, ...)                                   \
    __MK_LISTIFY_37(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(37, ##__VA_ARGS__)
#define __MK_LISTIFY_39(_s, _f, ...)                                   \
    __MK_LISTIFY_38(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(38, ##__VA_ARGS__)
#define __MK_LISTIFY_40(_s, _f, ...)                                   \
    __MK_LISTIFY_39(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(39, ##__VA_ARGS__)
#define __MK_LISTIFY_41(_s, _f, ...)                                   \
    __MK_LISTIFY_40(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(40, ##__VA_ARGS__)
#define __MK_LISTIFY_42(_s, _f, ...)                                   \
    __MK_LISTIFY_41(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(41, ##__VA_ARGS__)
#define __MK_LISTIFY_43(_s, _f, ...)                                   \
    __MK_LISTIFY_42(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(42, ##__VA_ARGS__)
#define __MK_LISTIFY_44(_s, _f, ...)                                   \
    __MK_LISTIFY_43(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(43, ##__VA_ARGS__)
#define __MK_LISTIFY_45(_s, _f, ...)                                   \
    __MK_LISTIFY_44(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(44, ##__VA_ARGS__)
#define __MK_LISTIFY_46(_s, _f, ...)                                   \
    __MK_LISTIFY_45(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(45, ##__VA_ARGS__)
#define __MK_LISTIFY_47(_s, _f, ...)                                   \
    __MK_LISTIFY_46(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(46, ##__VA_ARGS__)
#define __MK_LISTIFY_48(_s, _f, ...)                                   \
    __MK_LISTIFY_47(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(47, ##__VA_ARGS__)

/**
 * @brief 嵌套 LISTIFY — 额外传递 _node 和 _prop 参数给 fn
 *
 * 用于 MK_HT_NODE_PROP_ELEM_FOREACH，签名: fn(i, node, prop, ...)
 */
#define MK_LISTIFY_NEST(_n, _s, _f, ...)                                       \
    MK_CAT(__MK_LISTIFY_NEST_, _n)(_s, _f, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_0(_s, _f, ...)
#define __MK_LISTIFY_NEST_1(_s, _f, ...)    _f(0, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_2(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_1(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(1, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_3(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_2(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(2, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_4(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_3(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(3, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_5(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_4(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(4, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_6(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_5(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(5, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_7(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_6(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(6, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_8(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_7(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(7, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_9(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_8(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(8, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_10(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_9(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(9, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_11(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_10(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(10, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_12(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_11(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(11, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_13(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_12(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(12, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_14(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_13(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(13, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_15(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_14(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(14, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_16(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_15(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(15, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_17(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_16(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(16, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_18(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_17(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(17, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_19(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_18(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(18, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_20(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_19(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(19, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_21(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_20(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(20, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_22(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_21(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(21, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_23(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_22(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(22, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_24(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_23(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(23, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_25(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_24(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(24, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_26(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_25(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(25, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_27(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_26(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(26, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_28(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_27(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(27, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_29(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_28(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(28, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_30(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_29(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(29, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_31(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_30(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(30, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_32(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_31(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(31, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_33(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_32(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(32, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_34(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_33(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(33, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_35(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_34(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(34, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_36(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_35(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(35, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_37(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_36(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(36, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_38(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_37(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(37, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_39(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_38(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(38, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_40(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_39(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(39, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_41(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_40(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(40, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_42(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_41(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(41, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_43(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_42(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(42, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_44(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_43(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(43, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_45(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_44(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(44, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_46(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_45(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(45, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_47(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_46(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(46, ##__VA_ARGS__)
#define __MK_LISTIFY_NEST_48(_s, _f, ...)                                  \
    __MK_LISTIFY_NEST_47(_s, _f, ##__VA_ARGS__) MK_DE_BRACKET _s _f(47, ##__VA_ARGS__)

/** @} */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __MK_LISTIFY_H__ */
