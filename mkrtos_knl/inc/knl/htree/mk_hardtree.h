/**
 * @file mk_hardtree.h
 * @brief HardTree 设备树查询 API — 编译时宏系统
 *
 * 移植自 mr-library mr_hardtree.h，模仿 Zephyr devicetree API。
 *
 * 机制：HTC 编译器将 .hts/.htsi 编译为 mk_hardgen.h（仅含 #define 宏），
 * 本文件提供的查询宏通过 token pasting 从生成宏中提取属性值。
 *
 * 命名约定（生产宏前缀 __MK_HT_）：
 *   节点:     __MK_HT_N_S_soc_S_uart0       （路径 /soc/uart0）
 *   属性:     __MK_HT_N_S_..._P_baud_rate   （属性 baud_rate）
 *   数组元素: __MK_HT_N_S_..._P_pins_E_0_I_0（属性 pins, 元素 0, 索引 0）
 *   实例:     __MK_HT_N_S_INST_S_compat_S_0  （compatible 的第 0 个实例）
 *   标签:     __MK_HT_N_S_LABEL_S_my_label
 *   别名:     __MK_HT_N_S_ALIAS_S_my_alias
 *
 * @copyright (c) 2024-2026, MacRsh (original)
 *          (c) 2026, mkrtos-lite (adaptation)
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_DRIVER_HARDTREE_H__
#define __MK_DRIVER_HARDTREE_H__

#include "mk_listify.h"

/* 生成的头文件: build/generated/mk_hardgen.h (通过 -I 优先) */
#include <mk_hardgen.h>

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @addtogroup MK_HardTree
 * @{
 */

/* ================================================================
 * 路径查询
 * ================================================================ */

/** 检查路径是否存在 */
#define MK_HT_HAS_PATH(...)                                                    \
    MK_MACRO_IS_USED(MK_CAT(MK_HT_PATH(__VA_ARGS__), _EXIST))

/** 从路径获取节点宏 */
#define MK_HT_PATH(...)                                                        \
    MK_CAT(__MK_HT_N, MK_CAT_SEP(_S_, ##__VA_ARGS__))

/* ================================================================
 * 标签 (Label) 查询
 * ================================================================ */

#define MK_HT_HAS_LABEL(_name)                                                 \
    MK_MACRO_IS_USED(MK_CAT(MK_HT_LABEL(_name), _EXIST))

#define MK_HT_LABEL(_name)              MK_HT_PATH(LABEL, _name)

/* ================================================================
 * 别名 (Alias) 查询
 * ================================================================ */

#define MK_HT_HAS_ALIAS(_name)                                                 \
    MK_MACRO_IS_USED(MK_CAT(MK_HT_ALIAS(_name), _EXIST))

#define MK_HT_ALIAS(_name)              MK_HT_PATH(ALIAS, _name)

/* ================================================================
 * 实例 (Instance) 查询 — 按 compatible 字符串
 * ================================================================ */

/** 检查是否有该 compatible 的实例 */
#define MK_HT_HAS_INST(_compat)                                                \
    MK_MACRO_IS_USED(MK_CAT(MK_HT_PATH(INST, _compat), _EXIST))

/** 获取实例数量 */
#define MK_HT_INST_NUM(_compat)         MK_CAT(MK_HT_PATH(INST, _compat), _NUM)

/** 获取第 _id 个实例的节点宏 */
#define MK_HT_INST(_compat, _id)        MK_HT_PATH(INST, _compat, _id)

/** 遍历所有实例: fn(0, ...); fn(1, ...); ... fn(N-1, ...) */
#define MK_HT_INST_FOREACH(_compat, _fn, ...)                                  \
    MK_MACRO_IF(                                                               \
        MK_HT_HAS_INST(_compat),                                               \
        (MK_LISTIFY(MK_HT_INST_NUM(_compat), (;), _fn, ##__VA_ARGS__)), ())

/* ================================================================
 * 属性 (Property) 查询
 * ================================================================ */

/** 检查属性是否存在 */
#define MK_HT_NODE_HAS_PROP(_node, _prop)                                      \
    MK_MACRO_IS_USED(MK_CAT(_node, MK_CAT_SEP(_P_, _prop), _EXIST))

/** 获取属性值 — 两级展开以支持 phandle 嵌套解析 */
#define MK_HT_NODE_PROP(_node, _prop)   __MK_HT_NODE_PROP(_node, _prop)
#define __MK_HT_NODE_PROP(_node, _prop) MK_CAT(_node, MK_CAT_SEP(_P_, _prop))

/** 获取属性值或默认值 */
#define MK_HT_NODE_PROP_OR(_node, _prop, _default)                             \
    MK_MACRO_IF(MK_HT_NODE_HAS_PROP(_node, _prop),                             \
                (MK_HT_NODE_PROP(_node, _prop)), (_default))

/* ================================================================
 * 属性数组元素查询
 *
 * 设备树中 <&gpioa 9 7 &gpiob 6 4> 这样的 expanded array 在生成宏中表示为:
 *   _P_pinctrl_0_E_0_I_0 → __MK_HT_N_S_LABEL_S_gpioa
 *   _P_pinctrl_0_E_0_I_1 → 9
 *   _P_pinctrl_0_E_0_I_2 → 7
 *   _P_pinctrl_0_E_1_I_0 → __MK_HT_N_S_LABEL_S_gpiob
 *   ...
 *   _P_pinctrl_0_E_NUM → 2
 * ================================================================ */

/** 检查属性数组元素是否存在 */
#define MK_HT_NODE_HAS_PROP_ELEM(_node, _prop, _elem, _idx)                    \
    MK_HT_NODE_HAS_PROP(_node, MK_CAT(_prop, _E_, _elem, _I_, _idx))

/** 获取属性数组元素 */
#define MK_HT_NODE_PROP_ELEM(_node, _prop, _elem, _idx)                        \
    MK_HT_NODE_PROP(_node, MK_CAT(_prop, _E_, _elem, _I_, _idx))

/** 获取属性数组元素或默认值 */
#define MK_HT_NODE_PROP_ELEM_OR(_node, _prop, _elem, _idx, _default)           \
    MK_MACRO_IF(MK_HT_NODE_HAS_PROP_ELEM(_node, _prop, _elem, _idx),           \
                (MK_HT_NODE_PROP_ELEM(_node, _prop, _elem, _idx)), (_default))

/** 遍历属性数组的所有元素组: fn(0, node, prop, ...); fn(1, node, prop, ...) */
#define MK_HT_NODE_PROP_ELEM_FOREACH(_node, _prop, _fn, ...)                   \
    MK_LISTIFY_NEST(MK_CAT(_node, _P_, _prop, _E, _NUM), (, ), _fn, _node,     \
                    _prop, ##__VA_ARGS__)

/* ================================================================
 * 节点元数据
 * ================================================================ */

#define MK_HT_NODE_NAME(_node)          MK_HT_NODE_PROP(_node, NAME)
#define MK_HT_NODE_PATH(_node)          MK_HT_NODE_PROP(_node, PATH)

#define MK_HT_NODE_HAS_PARENT(_node)    MK_HT_NODE_HAS_PROP(_node, PARENT)
#define MK_HT_NODE_PARENT(_node)        MK_HT_NODE_PROP(_node, PARENT)

#define MK_HT_NODE_HAS_ADDR(_node)      MK_HT_NODE_HAS_PROP(_node, ADDR)
#define MK_HT_NODE_ADDR(_node)          MK_HT_NODE_PROP(_node, ADDR)


/**
 * @brief #if 安全模式: MK_HT_NODE_HAS_PROP / MK_HT_DRIVER_HAS_PROP
 *
 * 这些宏内部使用 MK_CAT(##) 操作符，在 #if 预处理指令中无法正确展开。
 * 在 #if 中使用时，需通过中间 #define 先强制展开：
 *
 * @code
 *   #define __MY_CHECK MK_HT_NODE_HAS_PROP(node, my_prop)
 *   #if __MY_CHECK
 *   #define FEATURE_ENABLED 1
 *   #else
 *   #define FEATURE_ENABLED 0
 *   #endif
 * @endcode
 *
 * 参考 uart.c 中 UART_INTR_TX_ENABLED 的定义方式。
 */

/** @} */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __MK_DRIVER_HARDTREE_H__ */
