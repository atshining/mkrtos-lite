/**
 * @file mk_ht_gpio.h
 * @brief GPIO 设备树集成 — 提供 GPIO 驱动从设备树获取配置的便捷宏
 *
 * 用法:
 * @code
 *   #define MK_HT_COMPAT  st_stm32_gpio
 *   #include "htree/mk_hardtree_driver.h"
 *
 *   // 声明每个实例的芯片结构体
 *   #define MK_GPIO_CHIP_DECLARE(_id) \
 *       static mk_gpio_chip_t MK_CAT(gpio_chip_, _id);
 *   MK_HT_DRIVER_FOREACH(MK_GPIO_CHIP_DECLARE);
 *
 *   // 初始化
 *   static void gpio_init(void) {
 *       #define MK_GPIO_CHIP_INIT(_id)  ... \
 *       MK_HT_DRIVER_FOREACH(MK_GPIO_CHIP_INIT);
 *   }
 *   MK_INIT_HIGH_HAD(gpio_init);
 * @endcode
 *
 * @copyright (c) 2026, mkrtos-lite
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_HT_GPIO_H__
#define __MK_HT_GPIO_H__

#include "mk_hardtree_driver.h"
#include "mk_ht_pinctrl.h"

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @addtogroup MK_HardTree_GPIO
 * @{
 */

/**
 * @brief 从设备树属性获取驱动实例的 reg 基址
 * @param _id  实例索引 (0..N-1)
 */
#define MK_HT_GPIO_REG(_id)             MK_HT_DRIVER_PROP(_id, reg)

/**
 * @brief 从设备树属性获取驱动实例的 label 名称
 * @param _id  实例索引
 */
#define MK_HT_GPIO_LABEL(_id)           MK_HT_DRIVER_PROP(_id, label)

/**
 * @brief 从设备树属性获取驱动实例的 ngpios (引脚数)
 * @param _id  实例索引
 */
#define MK_HT_GPIO_NGPIOS(_id)          MK_HT_DRIVER_PROP_ELEM(_id, ngpios, 0, 0)

/**
 * @brief 从设备树属性获取驱动实例的 port-source (EXTI 端口源)
 * @param _id  实例索引
 */
#define MK_HT_GPIO_PORT_SOURCE(_id)     MK_HT_DRIVER_PROP_ELEM(_id, port_source, 0, 0)

/** @} */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __MK_HT_GPIO_H__ */
