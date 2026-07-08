/**
 * @file spi_stm32.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F2xx SPI 驱动 — 主模式、chardev、可选中断
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 支持 SPI1 (/dev/spi0), SPI2 (/dev/spi1), SPI3 (/dev/spi2)。
 * 每个总线通过 Kconfig 独立启用。
 *
 * GPIO 引脚配置通过 gpio_core 子系统完成，不再直接调用 BSP API。
 *
 * 中断模式通过 CONFIG_SPI_INTERRUPT 编译期开关 + MK_SPI_IOC_SET_MODE
 * ioctl 运行时切换。默认启动为轮询模式。
 */
#include <spi_core.h>
#include <gpio_core.h>
#include <irq.h>
#include <auto_call.h>
#include <util.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>

/* HardTree */
#define MK_HT_COMPAT  st_stm32_spi
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#include "htree/mk_ht_pinctrl.h"

#include <stm32f2xx_spi.h>
#include <stm32f2xx_rcc.h>
#include <misc.h>

/* ================================================================
 * IRQ 索引（CMSIS NVIC 号，0-based）
 * ================================================================ */

#define SPI1_IRQ_INX  35
#define SPI2_IRQ_INX  36
#define SPI3_IRQ_INX  51

/* ================================================================
 * 默认 SPI 配置 — cpol/cpha 从设备树获取，其余保持 BSP 默认值
 * ================================================================ */

/*
 * SPI RX 缓冲区大小从 per-SPI 设备树属性获取。
 * 设备树: rx-buf-size = <256>;
 */
#define MK_SPI_RX_BUF_SIZE(_id)   MK_HT_DRIVER_PROP_ELEM_OR(_id, rx_buf_size, 0, 0, 256)

/*
 * CPOL/CPHA 从设备树标志属性获取：
 *   spi-cpol; → CPOL=1 (High), 无此属性 → CPOL=0 (Low)
 *   spi-cpha; → CPHA=1 (2Edge), 无此属性 → CPHA=0 (1Edge)
 */
#define MK_SPI_PER_INST_CONFIG(_id) \
    (mk_spi_config_t){ \
        .mode       = 0x0104, /* SPI_Mode_Master */ \
        .direction  = 0x0000, /* SPI_Direction_2Lines_FullDuplex */ \
        .data_size  = 0x0000, /* SPI_DataSize_8b */ \
        .cpol       = MK_HT_DRIVER_HAS_PROP(_id, spi_cpol) ? 0x0002 : 0x0000, \
        .cpha       = MK_HT_DRIVER_HAS_PROP(_id, spi_cpha) ? 0x0001 : 0x0000, \
        .first_bit  = 0x0000, /* SPI_FirstBit_MSB */ \
        .prescaler  = 0x0038, /* SPI_BaudRatePrescaler_256 */ \
        .nss        = 0x0200, /* SPI_NSS_Soft */ \
        .crc_poly   = 0, \
    }

/* ================================================================
 * GPIO 引脚描述表（通过 GPIO 子系统配置）
 * ================================================================ */

/** 单个 SPI 引脚的 GPIO 子系统配置描述 */
typedef struct spi_pin_desc
{
    uint8_t chip_id;  /**< GPIO 芯片编号 (0=GPIOA, 1=GPIOB, ...) */
    uint8_t pin;      /**< 引脚编号 (0-15) */
    uint8_t af;       /**< 复用功能编号 (GPIO_AF_SPIx) */
} spi_pin_desc_t;

/* 引脚表从设备树 pinctrl-0 自动生成
 * pinctrl-0: <chip_id pin af ...> — 每组 3 元
 * NSS:[0,1,2] SCK:[3,4,5] MISO:[6,7,8] MOSI:[9,10,11] */
#define MK_SPI_PINS_DECLARE(_id) \
    static const spi_pin_desc_t MK_CAT(spi_pins_, _id)[] = { \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 0), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 1),  /* NSS pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 2) },/* NSS af */  \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 3), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 4),  /* SCK pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 5) },/* SCK af */  \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 6), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 7),  /* MISO pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 8) },/* MISO af */ \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 9), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 10), /* MOSI pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 11) },/* MOSI af */ \
    }
MK_HT_DRIVER_FOREACH(MK_SPI_PINS_DECLARE);

/**
 * @brief 通过 GPIO 子系统配置 SPI 总线的所有引脚
 *
 * 在 stm32_spi_init()（chardev open 回调）中调用，
 * 此时 GPIO 芯片已由 MK_INIT_HIGH_HAD 注册完毕。
 *
 * @param pins      引脚描述数组
 * @param pin_count 引脚数量（通常为 4）
 * @return 0 成功，负值失败
 */
static int spi_gpio_configure_pins(const spi_pin_desc_t *pins, int pin_count)
{
    int i;

    for (i = 0; i < pin_count; i++)
    {
        mk_gpio_chip_t *chip;
        mk_gpio_pin_config_t cfg;
        int ret;

        chip = mk_gpio_chip_find(pins[i].chip_id);
        if (!chip || !chip->ops || !chip->ops->configure_pin)
        {
            mk_gpio_chip_put(chip);
            return -ENODEV;
        }

        cfg.pin   = pins[i].pin;
        cfg.mode  = 0x02; /* GPIO_Mode_AF  */
        cfg.otype = 0x00; /* GPIO_OType_PP  */
        cfg.speed = 0x02; /* GPIO_Speed_50MHz */
        cfg.pupd  = 0x00; /* GPIO_PuPd_NOPULL */
        cfg.af    = pins[i].af;

        ret = chip->ops->configure_pin(chip, &cfg);
        mk_gpio_chip_put(chip);
        if (ret < 0)
        {
            return ret;
        }
    }

    return 0;
}

/* ================================================================
 * 驱动级状态
 * ================================================================ */

/** 跟踪每个总线的 IRQ 分配状态 */
static bool_t spi_irq_allocated[3] = {FALSE, FALSE, FALSE};

/** 获取 bus_id 对应的 IRQ 索引 */
static int get_spi_irq_inx(int bus_id)
{
    switch (bus_id)
    {
    case 0: return SPI1_IRQ_INX;
    case 1: return SPI2_IRQ_INX;
    case 2: return SPI3_IRQ_INX;
    default: return -1;
    }
}

/* ================================================================
 * ISR 处理
 * ================================================================ */

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)

/**
 * @brief SPI 通用中断处理函数
 *
 * 处理 TXE（发送缓冲区空）、RXNE（接收数据就绪）和 ERR（错误）中断。
 * TX 字节流由 mk_spi_core_isr_tx / mk_spi_core_isr_rx 管理，
 * 驱动仅负责往 SPI_DR 写入数据和读取数据。
 */
static void stm32_spi_irq_handler(mk_irq_entry_t *irq)
{
    mk_spi_bus_t *bus = (mk_spi_bus_t *)irq->priv;
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    /* RXNE：接收数据就绪 */
    if (SPI_I2S_GetITStatus(spi, SPI_I2S_IT_RXNE) != RESET)
    {
        uint16_t data = SPI_I2S_ReceiveData(spi);
        mk_spi_core_isr_rx(bus, (uint8_t)data);
    }

    /* TXE：发送缓冲区空 */
    if (SPI_I2S_GetITStatus(spi, SPI_I2S_IT_TXE) != RESET)
    {
        uint8_t data = mk_spi_core_isr_tx(bus);

        SPI_I2S_SendData(spi, data);

        if (bus->cur_pos >= bus->cur_len)
        {
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
        }
    }

    /* ERR：错误中断 */
    if (SPI_I2S_GetITStatus(spi, SPI_I2S_IT_ERR) != RESET)
    {
        SPI_I2S_ClearITPendingBit(spi, SPI_I2S_IT_ERR);
        (void)SPI_I2S_ReceiveData(spi);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, DISABLE);

        mk_sem_post_from_isr(&bus->transfer_done);
        mk_thread_schedule_defer();
    }
}

#endif /* CONFIG_SPI_INTERRUPT */

/* ================================================================
 * 驱动操作接口实现
 * ================================================================ */

/**
 * @brief 应用 mk_spi_config_t 到 STM32 SPI 硬件
 */
static void stm32_spi_apply_config(SPI_TypeDef *spi, const mk_spi_config_t *cfg)
{
    SPI_InitTypeDef init;

    SPI_Cmd(spi, DISABLE);

    SPI_StructInit(&init);
    /* 映射平台无关枚举 → STM32 BSP 值 */
    init.SPI_Mode              = (cfg->mode == MK_SPI_MODE_MASTER)
                                 ? SPI_Mode_Master : SPI_Mode_Slave;
    init.SPI_Direction         = (cfg->direction == MK_SPI_DIR_2LINES)
                                 ? SPI_Direction_2Lines_FullDuplex
                                 : SPI_Direction_2Lines_RxOnly;
    init.SPI_DataSize          = (cfg->data_size == MK_SPI_DATASIZE_16)
                                 ? SPI_DataSize_16b : SPI_DataSize_8b;
    init.SPI_CPOL              = (cfg->cpol == MK_SPI_CPOL_HIGH)
                                 ? SPI_CPOL_High : SPI_CPOL_Low;
    init.SPI_CPHA              = (cfg->cpha == MK_SPI_CPHA_2EDGE)
                                 ? SPI_CPHA_2Edge : SPI_CPHA_1Edge;
    init.SPI_FirstBit          = (cfg->first_bit == MK_SPI_FIRSTBIT_LSB)
                                 ? SPI_FirstBit_LSB : SPI_FirstBit_MSB;
    init.SPI_BaudRatePrescaler = (cfg->prescaler <= MK_SPI_PRESCALER_256)
                                 ? (cfg->prescaler == 0 ? SPI_BaudRatePrescaler_2
                                    : cfg->prescaler == 1 ? SPI_BaudRatePrescaler_4
                                    : cfg->prescaler == 2 ? SPI_BaudRatePrescaler_8
                                    : cfg->prescaler == 3 ? SPI_BaudRatePrescaler_16
                                    : cfg->prescaler == 4 ? SPI_BaudRatePrescaler_32
                                    : cfg->prescaler == 5 ? SPI_BaudRatePrescaler_64
                                    : cfg->prescaler == 6 ? SPI_BaudRatePrescaler_128
                                    : SPI_BaudRatePrescaler_256)
                                 : SPI_BaudRatePrescaler_2;
    init.SPI_NSS               = (cfg->nss == MK_SPI_NSS_HARD)
                                 ? SPI_NSS_Hard : SPI_NSS_Soft;
    init.SPI_CRCPolynomial     = cfg->crc_poly;
    SPI_Init(spi, &init);

    SPI_Cmd(spi, ENABLE);
}

/**
 * @brief 硬件初始化（chardev open 回调）
 *
 * 配置 GPIO 引脚（通过 gpio_core 子系统）→ 使能 SPI 时钟 →
 * 应用硬件配置 → 恢复中断状态（若曾启用）。
 */
static int stm32_spi_init(mk_spi_bus_t *bus)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi)
    {
        return -EINVAL;
    }

    /* 通过 GPIO 子系统配置 SPI 引脚 */
    {
        const spi_pin_desc_t *pins = NULL;
        int pin_count = 0;
        int ret;

        switch (bus->bus_id)
        {
#if MK_HT_DRIVER_NUM() > 0
        case 0:
            pins = MK_CAT(spi_pins_, 0);
            pin_count = (int)ARRARY_LEN(MK_CAT(spi_pins_, 0));
            break;
#endif
#if MK_HT_DRIVER_NUM() > 1
        case 1:
            pins = MK_CAT(spi_pins_, 1);
            pin_count = (int)ARRARY_LEN(MK_CAT(spi_pins_, 1));
            break;
#endif
#if MK_HT_DRIVER_NUM() > 2
        case 2:
            pins = MK_CAT(spi_pins_, 2);
            pin_count = (int)ARRARY_LEN(MK_CAT(spi_pins_, 2));
            break;
#endif
        default:
            return -EINVAL;
        }

        if (pins)
        {
            ret = spi_gpio_configure_pins(pins, pin_count);
            if (ret < 0)
            {
                return ret;
            }
        }
    }

    /* 使能 SPI 外设时钟 */
    switch (bus->bus_id)
    {
    case 0:
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_SPI1, ENABLE);
        break;
    case 1:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_SPI2, ENABLE);
        break;
    case 2:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_SPI3, ENABLE);
        break;
    default:
        return -EINVAL;
    }

    /* 应用当前配置 */
    stm32_spi_apply_config(spi, &bus->config);

    /* 如果已处于中断模式，恢复中断配置 */
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    if (bus->irq_mode && !spi_irq_allocated[bus->bus_id])
    {
        int irq_inx = get_spi_irq_inx(bus->bus_id);
        if (irq_inx >= 0)
        {
            mk_irq_alloc(irq_inx, bus, stm32_spi_irq_handler);
            mk_irq_enable(irq_inx);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, ENABLE);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, ENABLE);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, ENABLE);
            spi_irq_allocated[bus->bus_id] = TRUE;
        }
    }
#endif

    return 0;
}

/**
 * @brief 硬件去初始化
 */
static void stm32_spi_deinit(mk_spi_bus_t *bus)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi)
    {
        return;
    }

    SPI_Cmd(spi, DISABLE);

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    if (spi_irq_allocated[bus->bus_id])
    {
        int irq_inx = get_spi_irq_inx(bus->bus_id);
        if (irq_inx >= 0)
        {
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, DISABLE);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, DISABLE);
            mk_irq_disable(irq_inx);
            mk_irq_free(irq_inx);
            spi_irq_allocated[bus->bus_id] = FALSE;
        }
    }
#endif

    switch (bus->bus_id)
    {
    case 0:
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_SPI1, DISABLE);
        break;
    case 1:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_SPI2, DISABLE);
        break;
    case 2:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_SPI3, DISABLE);
        break;
    default:
        break;
    }
}

/**
 * @brief 应用配置到硬件
 */
static int stm32_spi_configure(mk_spi_bus_t *bus, const mk_spi_config_t *cfg)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi || !cfg)
    {
        return -EINVAL;
    }

    stm32_spi_apply_config(spi, cfg);
    return 0;
}

/**
 * @brief 轮询模式传输
 */
static int stm32_spi_transfer_poll(mk_spi_bus_t *bus, const uint8_t *tx,
                                    uint8_t *rx, size_t len)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;
    size_t i;

    if (!spi)
    {
        return -EINVAL;
    }

    for (i = 0; i < len; i++)
    {
        while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_TXE) == RESET)
        {
        }

        SPI_I2S_SendData(spi, tx ? tx[i] : 0xFF);

        while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_RXNE) == RESET)
        {
        }

        uint16_t data = SPI_I2S_ReceiveData(spi);
        if (rx)
        {
            rx[i] = (uint8_t)data;
        }
    }

    return (int)len;
}

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)

static int stm32_spi_transfer_start(mk_spi_bus_t *bus)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi || !spi_irq_allocated[bus->bus_id])
    {
        return -EINVAL;
    }

    SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, ENABLE);
    SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, ENABLE);
    SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, ENABLE);

    return 0;
}

static int stm32_spi_set_mode(mk_spi_bus_t *bus, int irq_mode)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;
    int irq_inx;

    if (!spi)
    {
        return -EINVAL;
    }

    irq_inx = get_spi_irq_inx(bus->bus_id);
    if (irq_inx < 0)
    {
        return -EINVAL;
    }

    if (irq_mode)
    {
        if (spi_irq_allocated[bus->bus_id])
        {
            return 0;
        }

        if (!mk_irq_alloc(irq_inx, bus, stm32_spi_irq_handler))
        {
            return -EBUSY;
        }

        SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, ENABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, ENABLE);

        mk_irq_enable(irq_inx);
        spi_irq_allocated[bus->bus_id] = TRUE;
    }
    else
    {
        if (!spi_irq_allocated[bus->bus_id])
        {
            return 0;
        }

        SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, DISABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, DISABLE);

        mk_irq_disable(irq_inx);
        mk_irq_free(irq_inx);
        spi_irq_allocated[bus->bus_id] = FALSE;
    }

    return 0;
}

#endif /* CONFIG_SPI_INTERRUPT */

/**
 * @brief STM32 SPI 驱动操作接口
 */
/**
 * @brief CS 片选控制 — SSI 位操作 (QEMU netduino2 兼容)
 */
static void stm32_spi_cs_control(mk_spi_bus_t *bus, int assert)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;
    if (assert) {
        spi->CR1 |= (1 << 8);   /* SSI=1 → NSS 有效 */
    } else {
        while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_BSY) == SET)
            ;
        spi->CR1 &= ~(1 << 8);  /* SSI=0 → NSS 无效 */
    }
}

static const mk_spi_bus_ops_t stm32_spi_ops = {
    .init           = stm32_spi_init,
    .deinit         = stm32_spi_deinit,
    .configure      = stm32_spi_configure,
    .transfer_poll  = stm32_spi_transfer_poll,
    .cs_control     = stm32_spi_cs_control,
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    .transfer_start = stm32_spi_transfer_start,
    .set_mode       = stm32_spi_set_mode,
#else
    .transfer_start = NULL,
    .set_mode       = NULL,
#endif
};

/* ================================================================
 * 各 SPI 总线静态实例
 * ================================================================ */

/* 由设备树 MK_HT_DRIVER_FOREACH 展开 */
#define MK_SPI_INST_DECLARE(_id) \
    static mk_spi_bus_t MK_CAT(spi, _id, _bus); \
    static uint8_t MK_CAT(spi, _id, _rx_mq_pool)[MK_SPI_RX_BUF_SIZE(_id)]; \
    static uint8_t MK_CAT(spi, _id, _tx_done_mq_pool)[CONFIG_SPI_TX_DONE_QUEUE_SIZE * 1]
MK_HT_DRIVER_FOREACH(MK_SPI_INST_DECLARE);

/* ================================================================
 * 单个总线初始化
 * ================================================================ */

/**
 * @brief 初始化单个 SPI 总线（通用）
 */
static void spi_bus_init_one(mk_spi_bus_t *bus, int bus_id, const char *name,
                              void *hw_base, mk_spi_config_t cfg,
                              uint8_t *rx_pool, size_t rx_pool_size,
                              uint8_t *tx_done_pool, size_t tx_done_pool_size)
{
    bus->bus_id   = bus_id;
    bus->name     = name;
    bus->hw_base  = hw_base;
    bus->config   = cfg;
    bus->ops      = &stm32_spi_ops;
    bus->irq_mode = 0;

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    (void)mk_mq_init(&bus->rx_mq, rx_pool, rx_pool_size,
                  rx_pool_size, 1);
    (void)mk_mq_init(&bus->tx_done_mq, tx_done_pool, tx_done_pool_size,
                  tx_done_pool_size, 1);
#else
    (void)rx_pool;
    (void)rx_pool_size;
    (void)tx_done_pool;
    (void)tx_done_pool_size;
#endif

    /* 注册总线（mk_spi_bus_register 内部完成 chardev 注册） */
    mk_spi_bus_register(bus);
}

/* ================================================================
 * 自动初始化入口
 * ================================================================ */

/**
 * @brief STM32 SPI 驱动总初始化
 *
 * 仅注册总线实例，GPIO 引脚配置延迟到 chardev open 时完成，
 * 以避免与 GPIO 子系统的 MK_INIT_HIGH_HAD 产生顺序依赖。
 */
static void spi_stm32_init(void)
{
#define MK_SPI_BUS_INIT(_id) \
    spi_bus_init_one(&MK_CAT(spi, _id, _bus), _id, \
                      "spi" MK_STR(_id), \
                      (void *)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0), \
                      MK_SPI_PER_INST_CONFIG(_id), \
                      MK_CAT(spi, _id, _rx_mq_pool), \
                      sizeof(MK_CAT(spi, _id, _rx_mq_pool)), \
                      MK_CAT(spi, _id, _tx_done_mq_pool), \
                      sizeof(MK_CAT(spi, _id, _tx_done_mq_pool)))
    MK_HT_DRIVER_FOREACH(MK_SPI_BUS_INIT);
}

MK_INIT_HIGH_HAD(spi_stm32_init);
