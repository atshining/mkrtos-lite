/**
 * @file mk_hardtree_driver.h
 * @brief HardTree 驱动集成宏
 *
 * 移植自 mr-library mr_driver.h 中的 MR_HT_DRIVER_* 宏。
 *
 * 用法：驱动源文件顶部定义 MK_HT_COMPAT，然后用 MK_HT_DRIVER_FOREACH
 * 遍历所有匹配的实例。
 *
 * @code
 *   // 在驱动文件中:
 *   #define MK_HT_COMPAT  st_stm32_gpio
 *
 *   // 声明实例
 *   #define MK_GPIO_CHIP_DECLARE(_id) \
 *       static mk_gpio_chip_t mk_gpio_chip_##_id;
 *   MK_HT_DRIVER_FOREACH(MK_GPIO_CHIP_DECLARE);
 *
 *   // 初始化
 *   static void gpio_init(void) {
 *       #define MK_GPIO_CHIP_INIT(_id) \
 *           gpio_chip_init_one(&mk_gpio_chip_##_id, _id, ...);
 *       MK_HT_DRIVER_FOREACH(MK_GPIO_CHIP_INIT);
 *   }
 *   MK_INIT_HIGH_HAD(gpio_init);
 * @endcode
 *
 * @copyright (c) 2024-2026, MacRsh (original)
 *          (c) 2026, mkrtos-lite (adaptation)
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_HARDTREE_DRIVER_H__
#define __MK_HARDTREE_DRIVER_H__

#include "mk_hardtree.h"

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @addtogroup MK_HardTree_Driver
 * @{
 */

/**
 * @brief MK_HT_COMPAT 必须在包含此头文件之前由驱动定义
 *
 * 例如: #define MK_HT_COMPAT  st_stm32_gpio
 */
#ifndef MK_HT_COMPAT
#pragma message "Warning: MK_HT_COMPAT not defined — mk_hardtree_driver.h requires it for instance macros"
#endif

/* ================================================================
 * 驱动实例查询
 * ================================================================ */

/** 检查是否有驱动实例 */
#define MK_HT_HAS_DRIVER()              MK_HT_HAS_INST(MK_HT_COMPAT)

/** 驱动实例数量 */
#define MK_HT_DRIVER_NUM()              MK_HT_INST_NUM(MK_HT_COMPAT)

/** 获取第 _id 个驱动实例的节点宏 */
#define MK_HT_DRIVER(_id)               MK_HT_INST(MK_HT_COMPAT, _id)

/**
 * @brief 遍历所有驱动实例
 *
 * @param _fn  函数/宏, 签名: fn(i, ...) — 其中 i 是实例索引 (0..N-1)
 * @param ...  传给 _fn 的额外参数
 */
#define MK_HT_DRIVER_FOREACH(_fn, ...)                                         \
    MK_HT_INST_FOREACH(MK_HT_COMPAT, _fn, ##__VA_ARGS__)

/* ================================================================
 * 驱动属性查询（便捷宏 — 隐式使用 MK_HT_DRIVER(_id)）
 * ================================================================ */

#define MK_HT_DRIVER_HAS_PROP(_id, _prop)                                      \
    MK_HT_NODE_HAS_PROP(MK_HT_DRIVER(_id), _prop)

#define MK_HT_DRIVER_PROP(_id, _prop)                                          \
    MK_HT_NODE_PROP(MK_HT_DRIVER(_id), _prop)

#define MK_HT_DRIVER_PROP_OR(_id, _prop, _default)                             \
    MK_HT_NODE_PROP_OR(MK_HT_DRIVER(_id), _prop, _default)

/* 属性数组元素 */
#define MK_HT_DRIVER_HAS_PROP_ELEM(_id, _prop, _elem, _idx)                    \
    MK_HT_NODE_HAS_PROP_ELEM(MK_HT_DRIVER(_id), _prop, _elem, _idx)

#define MK_HT_DRIVER_PROP_ELEM(_id, _prop, _elem, _idx)                        \
    MK_HT_NODE_PROP_ELEM(MK_HT_DRIVER(_id), _prop, _elem, _idx)

#define MK_HT_DRIVER_PROP_ELEM_OR(_id, _prop, _elem, _idx, _default)           \
    MK_HT_NODE_PROP_ELEM_OR(MK_HT_DRIVER(_id), _prop, _elem, _idx, _default)

#define MK_HT_DRIVER_PROP_ELEM_FOREACH(_id, _prop, _fn, ...)                   \
    MK_HT_NODE_PROP_ELEM_FOREACH(MK_HT_DRIVER(_id), _prop, _fn, ##__VA_ARGS__)

/* 驱动实例元数据 */
#define MK_HT_DRIVER_NAME(_id)          MK_HT_NODE_NAME(MK_HT_DRIVER(_id))
#define MK_HT_DRIVER_PATH(_id)          MK_HT_NODE_PATH(MK_HT_DRIVER(_id))
#define MK_HT_DRIVER_HAS_PARENT(_id)    MK_HT_NODE_HAS_PARENT(MK_HT_DRIVER(_id))
#define MK_HT_DRIVER_PARENT(_id)        MK_HT_NODE_PARENT(MK_HT_DRIVER(_id))
#define MK_HT_DRIVER_HAS_ADDR(_id)      MK_HT_NODE_HAS_ADDR(MK_HT_DRIVER(_id))
#define MK_HT_DRIVER_ADDR(_id)          MK_HT_NODE_ADDR(MK_HT_DRIVER(_id))

/** @} */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __MK_HARDTREE_DRIVER_H__ */
