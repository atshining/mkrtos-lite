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
 * 默认 SPI 配置
 * ================================================================ */

static const mk_spi_config_t spi_default_config = {
    .mode       = 0x0104, /* SPI_Mode_Master */
    .direction  = 0x0000, /* SPI_Direction_2Lines_FullDuplex */
    .data_size  = 0x0000, /* SPI_DataSize_8b */
    .cpol       = 0x0000, /* SPI_CPOL_Low */
    .cpha       = 0x0000, /* SPI_CPHA_1Edge */
    .first_bit  = 0x0000, /* SPI_FirstBit_MSB */
    .prescaler  = 0x0038, /* SPI_BaudRatePrescaler_256 */
    .nss        = 0x0200, /* SPI_NSS_Soft */
    .crc_poly   = 0,
};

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

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI1)
/** SPI1: PA4(NSS), PA5(SCK), PA6(MISO), PA7(MOSI) — AF5 */
static const spi_pin_desc_t spi1_pins[] = {
    { 0, 4,  5 },  /* NSS  */
    { 0, 5,  5 },  /* SCK  */
    { 0, 6,  5 },  /* MISO */
    { 0, 7,  5 },  /* MOSI */
};
#endif

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI2)
/** SPI2: PB12(NSS), PB13(SCK), PB14(MISO), PB15(MOSI) — AF5 */
static const spi_pin_desc_t spi2_pins[] = {
    { 1, 12, 5 },  /* NSS  */
    { 1, 13, 5 },  /* SCK  */
    { 1, 14, 5 },  /* MISO */
    { 1, 15, 5 },  /* MOSI */
};
#endif

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI3)
/** SPI3: PA15(NSS), PB3(SCK), PB4(MISO), PB5(MOSI) — AF6 */
static const spi_pin_desc_t spi3_pins[] = {
    { 0, 15, 6 },  /* NSS  */
    { 1, 3,  6 },  /* SCK  */
    { 1, 4,  6 },  /* MISO */
    { 1, 5,  6 },  /* MOSI */
};
#endif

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
    init.SPI_Mode              = cfg->mode;
    init.SPI_Direction         = cfg->direction;
    init.SPI_DataSize          = cfg->data_size;
    init.SPI_CPOL              = cfg->cpol;
    init.SPI_CPHA              = cfg->cpha;
    init.SPI_FirstBit          = cfg->first_bit;
    init.SPI_BaudRatePrescaler = cfg->prescaler;
    init.SPI_NSS               = cfg->nss;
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
#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI1)
        case 0:
            pins = spi1_pins;
            pin_count = (int)ARRARY_LEN(spi1_pins);
            break;
#endif
#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI2)
        case 1:
            pins = spi2_pins;
            pin_count = (int)ARRARY_LEN(spi2_pins);
            break;
#endif
#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI3)
        case 2:
            pins = spi3_pins;
            pin_count = (int)ARRARY_LEN(spi3_pins);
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
static const mk_spi_bus_ops_t stm32_spi_ops = {
    .init           = stm32_spi_init,
    .deinit         = stm32_spi_deinit,
    .configure      = stm32_spi_configure,
    .transfer_poll  = stm32_spi_transfer_poll,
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

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI1)

#define SPI0_RX_BUF_SIZE  CONFIG_SPI_RX_BUF_SIZE
#define SPI0_TX_DONE_SIZE CONFIG_SPI_TX_DONE_QUEUE_SIZE

static mk_spi_bus_t spi0_bus;
static uint8_t spi0_rx_mq_pool[SPI0_RX_BUF_SIZE * 1];
static uint8_t spi0_tx_done_mq_pool[SPI0_TX_DONE_SIZE * 1];

#endif /* CONFIG_DRV_SPI_STM32_SPI1 */

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI2)

#define SPI1_RX_BUF_SIZE  CONFIG_SPI_RX_BUF_SIZE
#define SPI1_TX_DONE_SIZE CONFIG_SPI_TX_DONE_QUEUE_SIZE

static mk_spi_bus_t spi1_bus;
static uint8_t spi1_rx_mq_pool[SPI1_RX_BUF_SIZE * 1];
static uint8_t spi1_tx_done_mq_pool[SPI1_TX_DONE_SIZE * 1];

#endif /* CONFIG_DRV_SPI_STM32_SPI2 */

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI3)

#define SPI2_RX_BUF_SIZE  CONFIG_SPI_RX_BUF_SIZE
#define SPI2_TX_DONE_SIZE CONFIG_SPI_TX_DONE_QUEUE_SIZE

static mk_spi_bus_t spi2_bus;
static uint8_t spi2_rx_mq_pool[SPI2_RX_BUF_SIZE * 1];
static uint8_t spi2_tx_done_mq_pool[SPI2_TX_DONE_SIZE * 1];

#endif /* CONFIG_DRV_SPI_STM32_SPI3 */

/* ================================================================
 * 单个总线初始化
 * ================================================================ */

/**
 * @brief 初始化单个 SPI 总线（通用）
 */
static void spi_bus_init_one(mk_spi_bus_t *bus, int bus_id, const char *name,
                              void *hw_base, uint8_t *rx_pool, size_t rx_pool_size,
                              uint8_t *tx_done_pool, size_t tx_done_pool_size)
{
    bus->bus_id   = bus_id;
    bus->name     = name;
    bus->hw_base  = hw_base;
    bus->config   = spi_default_config;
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

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI1)
    spi_bus_init_one(&spi0_bus, 0, "spi0", SPI1,
                      spi0_rx_mq_pool, sizeof(spi0_rx_mq_pool),
                      spi0_tx_done_mq_pool, sizeof(spi0_tx_done_mq_pool));
#endif

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI2)
    spi_bus_init_one(&spi1_bus, 1, "spi1", SPI2,
                      spi1_rx_mq_pool, sizeof(spi1_rx_mq_pool),
                      spi1_tx_done_mq_pool, sizeof(spi1_tx_done_mq_pool));
#endif

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI3)
    spi_bus_init_one(&spi2_bus, 2, "spi2", SPI3,
                      spi2_rx_mq_pool, sizeof(spi2_rx_mq_pool),
                      spi2_tx_done_mq_pool, sizeof(spi2_tx_done_mq_pool));
#endif
}

MK_INIT_HIGH_HAD(spi_stm32_init);
