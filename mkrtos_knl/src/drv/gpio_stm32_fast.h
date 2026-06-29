/**
 * @file gpio_stm32_fast.h
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F2xx GPIO 快速模式 inline 函数 — 直接寄存器访问
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 使用前必须：
 * 1. 通过 gpio_chip_find_by_name() 获取 chip 指针
 * 2. 调用 MK_GPIO_IOC_SET_FAST 启用快速模式
 *
 * 此头文件包含 BSP 相关实现，仅可在驱动层或知晓硬件细节的代码中包含。
 */
#pragma once

#include <gpio_core.h>
#include <stm32f2xx_gpio.h>

/**
 * @brief 快速写引脚（直接寄存器访问）
 *
 * 无锁、无校验、无间接调用。无效参数时静默返回。
 */
static inline void gpio_fast_write_pin(mk_gpio_chip_t *chip,
                                        uint8_t pin, uint8_t value)
{
    GPIO_TypeDef *port;
    uint16_t mask;

    if (!chip || !(chip->flags & GPIO_CHIP_FLAG_FAST_MODE) ||
        pin >= GPIO_PINS_PER_CHIP)
    {
        return;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    mask = GPIO_PIN_MASK(pin);

    if (value)
    {
        GPIO_SetBits(port, mask);
    }
    else
    {
        GPIO_ResetBits(port, mask);
    }
}

/**
 * @brief 快速读引脚（直接寄存器访问）
 */
static inline uint8_t gpio_fast_read_pin(mk_gpio_chip_t *chip, uint8_t pin)
{
    GPIO_TypeDef *port;
    uint16_t mask;

    if (!chip || !(chip->flags & GPIO_CHIP_FLAG_FAST_MODE) ||
        pin >= GPIO_PINS_PER_CHIP)
    {
        return 0;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    mask = GPIO_PIN_MASK(pin);

    return GPIO_ReadInputDataBit(port, mask) ? 1 : 0;
}

/**
 * @brief 快速翻转引脚（直接寄存器访问）
 */
static inline void gpio_fast_toggle_pin(mk_gpio_chip_t *chip, uint8_t pin)
{
    GPIO_TypeDef *port;
    uint16_t mask;

    if (!chip || !(chip->flags & GPIO_CHIP_FLAG_FAST_MODE) ||
        pin >= GPIO_PINS_PER_CHIP)
    {
        return;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    mask = GPIO_PIN_MASK(pin);

    GPIO_ToggleBits(port, mask);
}
