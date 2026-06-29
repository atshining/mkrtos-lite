/**
 * @file gpio_stm32.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F2xx GPIO 驱动 — 主模式, chardev, 快速模式, EXTI 中断
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 支持 GPIOA (/dev/gpioA) 至 GPIOI (/dev/gpioI)。
 * 每个端口通过 Kconfig 独立启用。
 *
 * EXTI 中断：每个引脚可独立配置上升/下降/双边沿触发。
 * 使用 SYSCFG 映射端口到 EXTI 线，支持 poll(POLLIN) 等待事件。
 */
#include <gpio_core.h>
#include <irq.h>
#include <auto_call.h>
#include <util.h>
#include <err.h>

#include "gpio_stm32_fast.h"

#include <stm32f2xx_gpio.h>
#include <stm32f2xx_rcc.h>
#include <stm32f2xx_exti.h>
#include <stm32f2xx_syscfg.h>
#include <misc.h>

/* ================================================================
 * 端口常量
 * ================================================================ */

#define STM32_GPIO_MAX_CHIPS  9 /* GPIOA ~ GPIOI */

/** 端口名称与硬件基址对照表 */
static const char *stm32_gpio_names[STM32_GPIO_MAX_CHIPS] = {
    "gpioA", "gpioB", "gpioC", "gpioD", "gpioE",
    "gpioF", "gpioG", "gpioH", "gpioI"
};

static GPIO_TypeDef *stm32_gpio_bases[STM32_GPIO_MAX_CHIPS] = {
    GPIOA, GPIOB, GPIOC, GPIOD, GPIOE,
    GPIOF, GPIOG, GPIOH, GPIOI
};

static uint32_t stm32_gpio_rcc[STM32_GPIO_MAX_CHIPS] = {
    RCC_AHB1Periph_GPIOA, RCC_AHB1Periph_GPIOB, RCC_AHB1Periph_GPIOC,
    RCC_AHB1Periph_GPIOD, RCC_AHB1Periph_GPIOE, RCC_AHB1Periph_GPIOF,
    RCC_AHB1Periph_GPIOG, RCC_AHB1Periph_GPIOH, RCC_AHB1Periph_GPIOI
};

/* SYSCFG 端口源映射 */
static uint8_t stm32_gpio_port_sources[STM32_GPIO_MAX_CHIPS] = {
    EXTI_PortSourceGPIOA, EXTI_PortSourceGPIOB, EXTI_PortSourceGPIOC,
    EXTI_PortSourceGPIOD, EXTI_PortSourceGPIOE, EXTI_PortSourceGPIOF,
    EXTI_PortSourceGPIOG, EXTI_PortSourceGPIOH, EXTI_PortSourceGPIOI
};

/* ================================================================
 * EXTI 中断管理
 * ================================================================ */

/** EXTI 线 IRQ 索引（NVIC 绝对编号） */
#define EXTI0_IRQ_INX       6
#define EXTI1_IRQ_INX       7
#define EXTI2_IRQ_INX       8
#define EXTI3_IRQ_INX       9
#define EXTI4_IRQ_INX       10
#define EXTI9_5_IRQ_INX     23
#define EXTI15_10_IRQ_INX   40

/** 每个芯片的中断使能引脚位掩码 */
static uint16_t stm32_gpio_intr_enabled[STM32_GPIO_MAX_CHIPS];

/** EXTI 线到芯片的映射（每个 EXTI 线 0-15 被哪个芯片占用） */
static mk_gpio_chip_t *stm32_exti_chips[16];

/** EXTI IRQ 分配状态 */
static bool_t stm32_exti_irq_single[5];     /* EXTI0-4 各有一个独立 IRQ */
static bool_t stm32_exti_irq_9_5;           /* EXTI9_5 共享 IRQ */
static bool_t stm32_exti_irq_15_10;         /* EXTI15_10 共享 IRQ */

/**
 * @brief 获取 EXTI 线对应的 IRQ 索引
 */
static int stm32_exti_get_irq_inx(uint8_t exti_line)
{
    switch (exti_line)
    {
    case 0:  return EXTI0_IRQ_INX;
    case 1:  return EXTI1_IRQ_INX;
    case 2:  return EXTI2_IRQ_INX;
    case 3:  return EXTI3_IRQ_INX;
    case 4:  return EXTI4_IRQ_INX;
    case 5:
    case 6:
    case 7:
    case 8:
    case 9:  return EXTI9_5_IRQ_INX;
    default: return EXTI15_10_IRQ_INX;
    }
}

/**
 * @brief 获取 EXTI 触发边沿的 BSP 枚举值
 */
static EXTITrigger_TypeDef stm32_exti_trigger(uint8_t trigger)
{
    switch (trigger)
    {
    case GPIO_INTR_TRIG_RISING:  return EXTI_Trigger_Rising;
    case GPIO_INTR_TRIG_FALLING: return EXTI_Trigger_Falling;
    case GPIO_INTR_TRIG_BOTH:    return EXTI_Trigger_Rising_Falling;
    default:                     return EXTI_Trigger_Rising;
    }
}

/* ISR 函数前向声明 */
typedef void (*exti_isr_fn_t)(mk_irq_entry_t *);
static void stm32_exti0_isr(mk_irq_entry_t *irq);
static void stm32_exti1_isr(mk_irq_entry_t *irq);
static void stm32_exti2_isr(mk_irq_entry_t *irq);
static void stm32_exti3_isr(mk_irq_entry_t *irq);
static void stm32_exti4_isr(mk_irq_entry_t *irq);
static void stm32_exti9_5_isr(mk_irq_entry_t *irq);
static void stm32_exti15_10_isr(mk_irq_entry_t *irq);

/* ISR 处理函数表（按 EXTI 线索引，用于 mk_irq_alloc 注册） */
static const exti_isr_fn_t stm32_exti_isr_table[16] = {
    [0]  = stm32_exti0_isr,
    [1]  = stm32_exti1_isr,
    [2]  = stm32_exti2_isr,
    [3]  = stm32_exti3_isr,
    [4]  = stm32_exti4_isr,
    [5]  = stm32_exti9_5_isr,
    [6]  = stm32_exti9_5_isr,
    [7]  = stm32_exti9_5_isr,
    [8]  = stm32_exti9_5_isr,
    [9]  = stm32_exti9_5_isr,
    [10] = stm32_exti15_10_isr,
    [11] = stm32_exti15_10_isr,
    [12] = stm32_exti15_10_isr,
    [13] = stm32_exti15_10_isr,
    [14] = stm32_exti15_10_isr,
    [15] = stm32_exti15_10_isr,
};

/**
 * @brief 检查并确保 EXTI 线对应的 NVIC IRQ 已分配
 *
 * @param exti_line EXTI 线号 (0-15)
 * @return 0 成功，-EBUSY IRQ 已被占用
 */
static int stm32_exti_ensure_irq(uint8_t exti_line)
{    int irq_inx = stm32_exti_get_irq_inx(exti_line);
    bool_t *alloc_flag;
    void (*handler)(mk_irq_entry_t *);

    if (exti_line <= 4)
    {
        alloc_flag = &stm32_exti_irq_single[exti_line];
        handler = stm32_exti_isr_table[exti_line];
    }
    else if (exti_line <= 9)
    {
        alloc_flag = &stm32_exti_irq_9_5;
        handler = stm32_exti_isr_table[exti_line];
    }
    else
    {
        alloc_flag = &stm32_exti_irq_15_10;
        handler = stm32_exti_isr_table[exti_line];
    }

    if (*alloc_flag)
    {
        return 0; /* 已分配 */
    }

    /* 注册 ISR: priv 传 NULL, handler 通过全局 stm32_exti_chips[] 查找 */
    if (!mk_irq_alloc(irq_inx, NULL, handler))
    {
        return -EBUSY;
    }

    mk_irq_enable(irq_inx);
    *alloc_flag = TRUE;

    return 0;
}

/**
 * @brief 释放 EXTI 线对应的 NVIC IRQ（若该组所有线均已禁用）
 */
static void stm32_exti_release_irq(uint8_t exti_line)
{
    int irq_inx = stm32_exti_get_irq_inx(exti_line);
    bool_t *alloc_flag;
    int i;
    bool_t any_active;

    if (exti_line <= 4)
    {
        alloc_flag = &stm32_exti_irq_single[exti_line];
        any_active = (stm32_exti_chips[exti_line] != NULL);
    }
    else if (exti_line <= 9)
    {
        alloc_flag = &stm32_exti_irq_9_5;
        any_active = FALSE;
        for (i = 5; i <= 9; i++)
        {
            if (stm32_exti_chips[i] != NULL)
            {
                any_active = TRUE;
                break;
            }
        }
    }
    else
    {
        alloc_flag = &stm32_exti_irq_15_10;
        any_active = FALSE;
        for (i = 10; i <= 15; i++)
        {
            if (stm32_exti_chips[i] != NULL)
            {
                any_active = TRUE;
                break;
            }
        }
    }

    if (!any_active && *alloc_flag)
    {
        mk_irq_disable(irq_inx);
        mk_irq_free(irq_inx);
        *alloc_flag = FALSE;
    }
}

/* ================================================================
 * EXTI ISR 处理
 * ================================================================ */

/**
 * @brief EXTI0 ISR
 */
static void stm32_exti0_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    (void)irq;

    if (EXTI_GetITStatus(EXTI_Line0) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line0);
        chip = stm32_exti_chips[0];
        if (chip)
        {
            if (mk_gpio_chip_intr_notify(chip, 0))
            {
                mk_thread_schedule_defer();
            }
        }
    }
}

static void stm32_exti1_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    (void)irq;

    if (EXTI_GetITStatus(EXTI_Line1) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line1);
        chip = stm32_exti_chips[1];
        if (chip)
        {
            if (mk_gpio_chip_intr_notify(chip, 1))
            {
                mk_thread_schedule_defer();
            }
        }
    }
}

static void stm32_exti2_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    (void)irq;

    if (EXTI_GetITStatus(EXTI_Line2) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line2);
        chip = stm32_exti_chips[2];
        if (chip)
        {
            if (mk_gpio_chip_intr_notify(chip, 2))
            {
                mk_thread_schedule_defer();
            }
        }
    }
}

static void stm32_exti3_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    (void)irq;

    if (EXTI_GetITStatus(EXTI_Line3) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line3);
        chip = stm32_exti_chips[3];
        if (chip)
        {
            if (mk_gpio_chip_intr_notify(chip, 3))
            {
                mk_thread_schedule_defer();
            }
        }
    }
}

static void stm32_exti4_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    (void)irq;

    if (EXTI_GetITStatus(EXTI_Line4) != RESET)
    {
        EXTI_ClearITPendingBit(EXTI_Line4);
        chip = stm32_exti_chips[4];
        if (chip)
        {
            if (mk_gpio_chip_intr_notify(chip, 4))
            {
                mk_thread_schedule_defer();
            }
        }
    }
}

/**
 * @brief EXTI9_5 ISR — 共享 IRQ，检查线 5-9
 */
static void stm32_exti9_5_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    bool_t need_sched = FALSE;
    int line;
    (void)irq;

    static const uint32_t exti_lines[] = {
        EXTI_Line5, EXTI_Line6, EXTI_Line7, EXTI_Line8, EXTI_Line9
    };

    for (line = 5; line <= 9; line++)
    {
        if (EXTI_GetITStatus(exti_lines[line - 5]) != RESET)
        {
            EXTI_ClearITPendingBit(exti_lines[line - 5]);
            chip = stm32_exti_chips[line];
            if (chip)
            {
                if (mk_gpio_chip_intr_notify(chip, (uint8_t)line))
                {
                    need_sched = TRUE;
                }
            }
        }
    }

    if (need_sched)
    {
        mk_thread_schedule_defer();
    }
}

/**
 * @brief EXTI15_10 ISR — 共享 IRQ，检查线 10-15
 */
static void stm32_exti15_10_isr(mk_irq_entry_t *irq)
{
    mk_gpio_chip_t *chip;
    bool_t need_sched = FALSE;
    int line;
    (void)irq;

    static const uint32_t exti_lines[] = {
        EXTI_Line10, EXTI_Line11, EXTI_Line12,
        EXTI_Line13, EXTI_Line14, EXTI_Line15
    };

    for (line = 10; line <= 15; line++)
    {
        if (EXTI_GetITStatus(exti_lines[line - 10]) != RESET)
        {
            EXTI_ClearITPendingBit(exti_lines[line - 10]);
            chip = stm32_exti_chips[line];
            if (chip)
            {
                if (mk_gpio_chip_intr_notify(chip, (uint8_t)line))
                {
                    need_sched = TRUE;
                }
            }
        }
    }

    if (need_sched)
    {
        mk_thread_schedule_defer();
    }
}

/* ================================================================
 * 驱动操作接口实现
 * ================================================================ */

/**
 * @brief 硬件初始化 — 使能 RCC AHB1 时钟
 */
static int stm32_gpio_init(mk_gpio_chip_t *chip)
{
    if (!chip || chip->chip_id >= STM32_GPIO_MAX_CHIPS)
    {
        return -EINVAL;
    }

    RCC_AHB1PeriphClockCmd(stm32_gpio_rcc[chip->chip_id], ENABLE);

    return 0;
}

/**
 * @brief 硬件去初始化 — 禁用 RCC 时钟
 */
static void stm32_gpio_deinit(mk_gpio_chip_t *chip)
{
    if (!chip || chip->chip_id >= STM32_GPIO_MAX_CHIPS)
    {
        return;
    }

    RCC_AHB1PeriphClockCmd(stm32_gpio_rcc[chip->chip_id], DISABLE);
}

/**
 * @brief 配置单个引脚
 */
static int stm32_gpio_configure_pin(mk_gpio_chip_t *chip,
                                     const mk_gpio_pin_config_t *cfg)
{
    GPIO_TypeDef *port;
    GPIO_InitTypeDef init;
    uint16_t pin_mask;

    if (!chip || !cfg || cfg->pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    if (!port)
    {
        return -EINVAL;
    }

    pin_mask = GPIO_PIN_MASK(cfg->pin);

    /* 若为复用功能模式，先配置 AF */
    if (cfg->mode == 0x02) /* GPIO_Mode_AF */
    {
        GPIO_PinAFConfig(port, cfg->pin, cfg->af);
    }

    /* 填充并应用 GPIO 初始化结构体 */
    init.GPIO_Pin   = pin_mask;
    init.GPIO_Mode  = (GPIOMode_TypeDef)cfg->mode;
    init.GPIO_OType = (GPIOOType_TypeDef)cfg->otype;
    init.GPIO_Speed = (GPIOSpeed_TypeDef)cfg->speed;
    init.GPIO_PuPd  = (GPIOPuPd_TypeDef)cfg->pupd;
    GPIO_Init(port, &init);

    return 0;
}

static int stm32_gpio_write_pin(mk_gpio_chip_t *chip, uint8_t pin,
                                 uint8_t value)
{
    GPIO_TypeDef *port;
    uint16_t mask;

    if (!chip || pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    if (!port)
    {
        return -EINVAL;
    }

    mask = GPIO_PIN_MASK(pin);

    if (value)
    {
        GPIO_SetBits(port, mask);
    }
    else
    {
        GPIO_ResetBits(port, mask);
    }

    return 0;
}

static int stm32_gpio_read_pin(mk_gpio_chip_t *chip, uint8_t pin,
                                uint8_t *value)
{
    GPIO_TypeDef *port;
    uint16_t mask;

    if (!chip || !value || pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    if (!port)
    {
        return -EINVAL;
    }

    mask = GPIO_PIN_MASK(pin);
    *value = GPIO_ReadInputDataBit(port, mask) ? 1 : 0;

    return 0;
}

static int stm32_gpio_toggle_pin(mk_gpio_chip_t *chip, uint8_t pin)
{
    GPIO_TypeDef *port;
    uint16_t mask;

    if (!chip || pin >= GPIO_PINS_PER_CHIP)
    {
        return -EINVAL;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    if (!port)
    {
        return -EINVAL;
    }

    mask = GPIO_PIN_MASK(pin);
    GPIO_ToggleBits(port, mask);

    return 0;
}

static int stm32_gpio_write_port(mk_gpio_chip_t *chip, uint16_t value)
{
    GPIO_TypeDef *port;

    if (!chip)
    {
        return -EINVAL;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    if (!port)
    {
        return -EINVAL;
    }

    GPIO_Write(port, value);

    return 0;
}

static int stm32_gpio_read_port(mk_gpio_chip_t *chip, uint16_t *value)
{
    GPIO_TypeDef *port;

    if (!chip || !value)
    {
        return -EINVAL;
    }

    port = (GPIO_TypeDef *)chip->hw_base;
    if (!port)
    {
        return -EINVAL;
    }

    *value = GPIO_ReadInputData(port);

    return 0;
}

/**
 * @brief 启用引脚中断
 *
 * 配置 SYSCFG EXTI 线映射、EXTI 触发沿、NVIC 中断。
 * 同一 EXTI 线被不同 GPIO 端口共享，仅允许一个端口使用。
 */
static int stm32_gpio_intr_enable(mk_gpio_chip_t *chip, uint8_t pin,
                                   uint8_t trigger)
{
    uint8_t exti_line;
    uint16_t pin_mask;
    int ret;
    EXTI_InitTypeDef exti_init;

    if (!chip || pin >= GPIO_PINS_PER_CHIP ||
        chip->chip_id >= STM32_GPIO_MAX_CHIPS)
    {
        return -EINVAL;
    }

    exti_line = pin; /* 引脚编号 = EXTI 线编号 */
    pin_mask = GPIO_PIN_MASK(pin);

    /* 检查该 EXTI 线是否已被其他芯片占用 */
    if (stm32_exti_chips[exti_line] != NULL &&
        stm32_exti_chips[exti_line] != chip)
    {
        return -EBUSY;
    }

    /* 使能 SYSCFG 时钟 */
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_SYSCFG, ENABLE);

    /* 配置 SYSCFG：将 GPIO 端口映射到 EXTI 线 */
    SYSCFG_EXTILineConfig(stm32_gpio_port_sources[chip->chip_id], pin);

    /* 配置 EXTI */
    exti_init.EXTI_Line    = (uint32_t)pin_mask;
    exti_init.EXTI_Mode    = EXTI_Mode_Interrupt;
    exti_init.EXTI_Trigger = stm32_exti_trigger(trigger);
    exti_init.EXTI_LineCmd = ENABLE;
    EXTI_Init(&exti_init);

    /* 确保 NVIC IRQ 已分配 */
    ret = stm32_exti_ensure_irq(exti_line);
    if (ret < 0)
    {
        EXTI_InitTypeDef dis_init;
        dis_init.EXTI_Line    = (uint32_t)pin_mask;
        dis_init.EXTI_Mode    = EXTI_Mode_Interrupt;
        dis_init.EXTI_Trigger = EXTI_Trigger_Rising;
        dis_init.EXTI_LineCmd = DISABLE;
        EXTI_Init(&dis_init);
        return ret;
    }

    /* 记录状态 */
    stm32_exti_chips[exti_line] = chip;
    stm32_gpio_intr_enabled[chip->chip_id] |= pin_mask;

    return 0;
}

/**
 * @brief 禁用引脚中断
 */
static int stm32_gpio_intr_disable(mk_gpio_chip_t *chip, uint8_t pin)
{
    uint8_t exti_line;
    uint16_t pin_mask;
    EXTI_InitTypeDef exti_init;

    if (!chip || pin >= GPIO_PINS_PER_CHIP ||
        chip->chip_id >= STM32_GPIO_MAX_CHIPS)
    {
        return -EINVAL;
    }

    exti_line = pin;
    pin_mask = GPIO_PIN_MASK(pin);

    /* 禁用 EXTI */
    exti_init.EXTI_Line    = (uint32_t)pin_mask;
    exti_init.EXTI_Mode    = EXTI_Mode_Interrupt;
    exti_init.EXTI_Trigger = EXTI_Trigger_Rising;
    exti_init.EXTI_LineCmd = DISABLE;
    EXTI_Init(&exti_init);

    /* 清除状态 */
    stm32_gpio_intr_enabled[chip->chip_id] &= (uint16_t)(~pin_mask);
    stm32_exti_chips[exti_line] = NULL;

    /* 尝试释放 NVIC IRQ */
    stm32_exti_release_irq(exti_line);

    return 0;
}

static int stm32_gpio_set_fast_mode(mk_gpio_chip_t *chip, int enabled)
{
    (void)chip;
    (void)enabled;
    return 0;
}

/**
 * @brief STM32 GPIO 驱动操作接口
 */
static const mk_gpio_chip_ops_t stm32_gpio_ops = {
    .init           = stm32_gpio_init,
    .deinit         = stm32_gpio_deinit,
    .configure_pin  = stm32_gpio_configure_pin,
    .write_pin      = stm32_gpio_write_pin,
    .read_pin       = stm32_gpio_read_pin,
    .toggle_pin     = stm32_gpio_toggle_pin,
    .write_port     = stm32_gpio_write_port,
    .read_port      = stm32_gpio_read_port,
    .intr_enable    = stm32_gpio_intr_enable,
    .intr_disable   = stm32_gpio_intr_disable,
    .set_fast_mode  = stm32_gpio_set_fast_mode,
};

/* ================================================================
 * 各 GPIO 端口静态实例
 * ================================================================ */

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOA)
static mk_gpio_chip_t gpioa_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOB)
static mk_gpio_chip_t gpiob_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOC)
static mk_gpio_chip_t gpioc_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOD)
static mk_gpio_chip_t gpiod_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOE)
static mk_gpio_chip_t gpioe_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOF)
static mk_gpio_chip_t gpiof_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOG)
static mk_gpio_chip_t gpiog_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOH)
static mk_gpio_chip_t gpioh_chip;
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOI)
static mk_gpio_chip_t gpioi_chip;
#endif

/* ================================================================
 * 单端口初始化辅助
 * ================================================================ */

static void gpio_chip_init_one(mk_gpio_chip_t *chip, int id)
{
    chip->chip_id = (uint8_t)id;
    chip->name    = stm32_gpio_names[id];
    chip->hw_base = (void *)stm32_gpio_bases[id];
    chip->ops     = &stm32_gpio_ops;
    chip->flags   = 0;

    /* 注册芯片（mk_gpio_chip_register 内部完成 chardev 注册和 pin_cfgs 初始化） */
    mk_gpio_chip_register(chip);
}

/* ================================================================
 * 自动初始化入口
 * ================================================================ */

static void gpio_stm32_init(void)
{
#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOA)
    gpio_chip_init_one(&gpioa_chip, 0);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOB)
    gpio_chip_init_one(&gpiob_chip, 1);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOC)
    gpio_chip_init_one(&gpioc_chip, 2);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOD)
    gpio_chip_init_one(&gpiod_chip, 3);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOE)
    gpio_chip_init_one(&gpioe_chip, 4);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOF)
    gpio_chip_init_one(&gpiof_chip, 5);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOG)
    gpio_chip_init_one(&gpiog_chip, 6);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOH)
    gpio_chip_init_one(&gpioh_chip, 7);
#endif

#if IS_ENABLED(CONFIG_DRV_GPIO_STM32_GPIOI)
    gpio_chip_init_one(&gpioi_chip, 8);
#endif
}

MK_INIT_HIGH_HAD(gpio_stm32_init);
