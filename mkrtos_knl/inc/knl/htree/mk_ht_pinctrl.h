/**
 * @file mk_ht_pinctrl.h
 * @brief HardTree 引脚配置 spec 结构体
 *
 * 通用引脚描述，用于从设备树 pinctrl-0 属性提取 GPIO 引脚信息。
 *
 * pinctrl-0 格式: <&gpiox pin af ...>
 *   每组 [phandle, pin, af] 描述一个引脚的 GPIO 端口、编号和复用功能。
 *
 * @copyright (c) 2026, mkrtos-lite
 * @license SPDX-License-Identifier: Apache-2.0
 */

#ifndef __MK_HT_PINCTRL_H__
#define __MK_HT_PINCTRL_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

/**
 * @addtogroup MK_HardTree_Pinctrl
 * @{
 */

/** 通用引脚 spec — 从设备树 pinctrl-0 属性解析 */
typedef struct mk_ht_pin_spec {
    uint8_t chip_id;    /**< GPIO 芯片编号 (0=GPIOA, 1=GPIOB, ...) */
    uint8_t pin;        /**< 引脚编号 (0-15) */
    uint8_t af;         /**< 复用功能编号 (STM32 AF0-AF15) */
} mk_ht_pin_spec_t;

/**
 * @brief pinctrl-0 格式中各单元的索引偏移
 *
 * pinctrl-0 = <&gpiox pin af &gpiox pin af ...>
 * 每组 3 个单元: [PHANDLE, PIN, AF]
 * 每组 phandle 指向 GPIO 节点, chip_id 通过嵌套 MK_HT_NODE_PROP_ELEM 提取
 */
#define MK_PINCTRL_PHANDLE  0   /**< phandle (内层提取) or chip_id */
#define MK_PINCTRL_PIN      1   /**< 引脚编号 */
#define MK_PINCTRL_AF       2   /**< 复用功能编号 */
#define MK_PINCTRL_CELLS    3   /**< 每组单元数 */

/** @} */

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* __MK_HT_PINCTRL_H__ */
