/**
 * @file mk_hardtree_driver.h
 * @brief HardTree 驱动集成宏 — 编译时实例遍历与属性查询
 *
 * 移植自 mr-library mr_driver.h 中的 MR_HT_DRIVER_* 宏。
 *
 * ## 驱动规范模式 (Canonical Pattern)
 *
 * 以下模式已应用于 UART、SPI、I2C、GPIO 四个驱动，所有新驱动应遵循。
 *
 * ### 命名约定
 * - 设备结构体:   `MK_CAT(drv_prefix, _id, _dev_data)` 或 `MK_CAT(drv_prefix, _id, _bus)`
 * - 引脚表:       `MK_CAT(drv_prefix, _pins_, _id)`
 * - 缓冲区:       `MK_CAT(drv_prefix, _id, _rx_pool)` 等
 * - 初始化函数:   `MK_CAT(drv_prefix, _init_one)`
 *
 * ### HTS 查询规则
 * - **编译时**: HTS 宏查询（`MK_HT_DRIVER_PROP_ELEM` 等）必须放在
 *   `MK_HT_DRIVER_FOREACH` 展开的宏内部（如 `MK_xxx_INIT_ONE(_id)`），
 *   因为 _id 必须是编译时常量。
 * - **运行时**: 初始化函数通过参数接收编译时已解析的值，不应在函数体
 *   内使用 HTS 宏。
 *
 * ### Kconfig vs HTS 职责边界
 * ```
 *  HTS (设备树)                   Kconfig
 *  ├── reg/irq                     ├── 驱动编译开关 (CONFIG_DRV_*)
 *  ├── pinctrl-*                   ├── 子系统开关 (CONFIG_NETWORK)
 *  ├── clock-frequency             ├── 软件功能开关
 *  ├── tx-buf-size/rx-buf-size     ├── 调度器参数
 *  ├── current-speed/parity        ├── 文件系统参数
 *  ├── spi-cpol/spi-cpha           └── 调试选项
 *  ├── size (Flash 容量)
 *  └── status (okay/disabled)
 * ```
 *
 * ### 完整示例
 * @code
 *   // 驱动文件中:
 *   #define MK_HT_COMPAT  st_stm32_gpio
 *   #include "htree/mk_hardtree_driver.h"
 *
 *   // 1. 声明 per-instance 静态数据
 *   #define MK_GPIO_CHIP_DECLARE(_id) \
 *       static mk_gpio_chip_t MK_CAT(gpio_chip_, _id);
 *   MK_HT_DRIVER_FOREACH(MK_GPIO_CHIP_DECLARE);
 *
 *   // 2. per-instance 引脚表（如有）
 *   #define MK_GPIO_PINS_DECLARE(_id) \
 *       static const pin_desc_t MK_CAT(gpio_pins_, _id)[] = { ... };
 *   MK_HT_DRIVER_FOREACH(MK_GPIO_PINS_DECLARE);
 *
 *   // 3. 运行时初始化函数 — 接收编译时已解析的值
 *   static void gpio_chip_init_one(mk_gpio_chip_t *chip, int id,
 *                                   const char *name, void *hw_base)
 *   {
 *       chip->chip_id = (uint8_t)id;
 *       chip->name    = name;    // 来自 HTS 编译时解析
 *       chip->hw_base = hw_base;
 *       mk_gpio_chip_register(chip);
 *   }
 *
 *   // 4. 自动初始化入口 — HTS 宏在 FOREACH 内部展开
 *   static void gpio_stm32_init(void)
 *   {
 *   #define MK_GPIO_INIT_ONE(_id) \
 *       gpio_chip_init_one(&MK_CAT(gpio_chip_, _id), _id, \
 *           MK_HT_DRIVER_PROP(_id, label), \
 *           (void *)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0))
 *       MK_HT_DRIVER_FOREACH(MK_GPIO_INIT_ONE);
 *   }
 *   MK_INIT_HIGH_HAD(gpio_stm32_init);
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
