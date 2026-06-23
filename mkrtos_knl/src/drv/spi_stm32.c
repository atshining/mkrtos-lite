/**
 * @file spi_stm32.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F2xx SPI 驱动 — 主模式、chardev、可选中断
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 支持 SPI1 (/dev/spi0), SPI2 (/dev/spi1), SPI3 (/dev/spi2)。
 * 每个总线通过 Kconfig 独立启用。
 *
 * 中断模式通过 CONFIG_SPI_INTERRUPT 编译期开关 + SPI_IOC_SET_MODE
 * ioctl 运行时切换。默认启动为轮询模式。
 */
#include <spi_core.h>
#include <irq.h>
#include <auto_call.h>
#include <util.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>

#include <stm32f2xx_spi.h>
#include <stm32f2xx_gpio.h>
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

static const spi_config_t spi_default_config = {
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
 * GPIO 引脚配置宏
 * ================================================================ */

/**
 * @brief 辅助：配置单个 GPIO 引脚为复用推挽输出
 */
static void gpio_config_pin(GPIO_TypeDef *port, uint16_t pin,
                             uint8_t af, GPIOOType_TypeDef otype)
{
    GPIO_InitTypeDef init;

    GPIO_PinAFConfig(port, pin, af);

    init.GPIO_Pin   = (uint16_t)(1 << pin);
    init.GPIO_Mode  = GPIO_Mode_AF;
    init.GPIO_OType = otype;
    init.GPIO_Speed = GPIO_Speed_50MHz;
    init.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(port, &init);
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
 * TX 字节流由 spi_core_isr_tx / spi_core_isr_rx 管理，
 * 驱动仅负责往 SPI_DR 写入数据和读取数据。
 */
static void stm32_spi_irq_handler(irq_entry_t *irq)
{
    spi_bus_t *bus = (spi_bus_t *)irq->priv;
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    /* RXNE：接收数据就绪 */
    if (SPI_I2S_GetITStatus(spi, SPI_I2S_IT_RXNE) != RESET)
    {
        uint16_t data = SPI_I2S_ReceiveData(spi);
        spi_core_isr_rx(bus, (uint8_t)data);
    }

    /* TXE：发送缓冲区空 */
    if (SPI_I2S_GetITStatus(spi, SPI_I2S_IT_TXE) != RESET)
    {
        uint8_t data = spi_core_isr_tx(bus);

        /* 始终发送 spi_core_isr_tx 返回的字节（可能是数据或占位 0xFF） */
        SPI_I2S_SendData(spi, data);

        /* 传输完成 → 禁用 TXE 中断，避免重复触发 */
        if (bus->cur_pos >= bus->cur_len)
        {
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
        }
    }

    /* ERR：错误中断（溢出、模式错误等） */
    if (SPI_I2S_GetITStatus(spi, SPI_I2S_IT_ERR) != RESET)
    {
        /* 读取状态寄存器并清除错误标志 */
        SPI_I2S_ClearITPendingBit(spi, SPI_I2S_IT_ERR);

        /*
         * 错误恢复：读取 DR 清空残留数据，禁用 TXE 中断，
         * 通知等待线程传输失败。
         */
        (void)SPI_I2S_ReceiveData(spi);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, DISABLE);

        sem_post_from_isr(&bus->transfer_done);
        thread_schedule_defer();
    }
}

#endif /* CONFIG_SPI_INTERRUPT */

/* ================================================================
 * 驱动操作接口实现
 * ================================================================ */

/**
 * @brief 应用 spi_config_t 到 STM32 SPI 硬件
 */
static void stm32_spi_apply_config(SPI_TypeDef *spi, const spi_config_t *cfg)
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
 * @brief 硬件初始化
 */
static int stm32_spi_init(spi_bus_t *bus)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi)
    {
        return -EINVAL;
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

    /* 应用默认配置 */
    stm32_spi_apply_config(spi, &bus->config);

    /* 如果已处于中断模式，恢复中断配置 */
#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    if (bus->irq_mode && !spi_irq_allocated[bus->bus_id])
    {
        int irq_inx = get_spi_irq_inx(bus->bus_id);
        if (irq_inx >= 0)
        {
            irq_alloc(irq_inx, bus, stm32_spi_irq_handler);
            irq_enable(irq_inx);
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
static void stm32_spi_deinit(spi_bus_t *bus)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi)
    {
        return;
    }

    /* 禁用 SPI 外设 */
    SPI_Cmd(spi, DISABLE);

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)
    /* 释放中断资源 */
    if (spi_irq_allocated[bus->bus_id])
    {
        int irq_inx = get_spi_irq_inx(bus->bus_id);
        if (irq_inx >= 0)
        {
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, DISABLE);
            SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, DISABLE);
            irq_disable(irq_inx);
            irq_free(irq_inx);
            spi_irq_allocated[bus->bus_id] = FALSE;
        }
    }
#endif

    /* 禁用 RCC 时钟以省电 */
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
static int stm32_spi_configure(spi_bus_t *bus, const spi_config_t *cfg)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi)
    {
        return -EINVAL;
    }

    if (!cfg)
    {
        return -EINVAL;
    }

    stm32_spi_apply_config(spi, cfg);
    return 0;
}

/**
 * @brief 轮询模式传输
 *
 * 逐字节阻塞发送/接收。等待 TXE 标志写入数据，等待 RXNE 标志读取数据。
 */
static int stm32_spi_transfer_poll(spi_bus_t *bus, const uint8_t *tx,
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
        /* 等待发送缓冲区空 */
        while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_TXE) == RESET)
        {
            /* 忙等 */
        }

        /* 发送字节（若无数据则发 0xFF） */
        SPI_I2S_SendData(spi, tx ? tx[i] : 0xFF);

        /* 等待接收数据就绪 */
        while (SPI_I2S_GetFlagStatus(spi, SPI_I2S_FLAG_RXNE) == RESET)
        {
            /* 忙等 */
        }

        /* 读取接收字节 */
        uint16_t data = SPI_I2S_ReceiveData(spi);
        if (rx)
        {
            rx[i] = (uint8_t)data;
        }
    }

    return (int)len;
}

#if IS_ENABLED(CONFIG_SPI_INTERRUPT)

/**
 * @brief 启动中断模式传输
 *
 * 使能 TXE、RXNE、ERR 中断，第一个 TXE 中断将触发首字节发送。
 */
static int stm32_spi_transfer_start(spi_bus_t *bus)
{
    SPI_TypeDef *spi = (SPI_TypeDef *)bus->hw_base;

    if (!spi)
    {
        return -EINVAL;
    }

    if (!spi_irq_allocated[bus->bus_id])
    {
        return -EINVAL;
    }

    /* 使能 TX 中断 — TXE 立即置位（缓冲区为空），触发首字节发送 */
    SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, ENABLE);
    SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, ENABLE);
    SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, ENABLE);

    return 0;
}

/**
 * @brief 切换中断/轮询模式
 *
 * 中断模式：分配 IRQ、使能 NVIC、配置 SPI 中断源
 * 轮询模式：禁用 SPI 中断、释放 IRQ
 */
static int stm32_spi_set_mode(spi_bus_t *bus, int irq_mode)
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
        /* 切换到中断模式 */
        if (spi_irq_allocated[bus->bus_id])
        {
            return 0; /* 已处于中断模式 */
        }

        if (!irq_alloc(irq_inx, bus, stm32_spi_irq_handler))
        {
            return -EBUSY;
        }

        SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, ENABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, ENABLE);
        /* TXE 在 transfer_start 时按需使能 */

        irq_enable(irq_inx);
        spi_irq_allocated[bus->bus_id] = TRUE;
    }
    else
    {
        /* 切换到轮询模式 */
        if (!spi_irq_allocated[bus->bus_id])
        {
            return 0; /* 已处于轮询模式 */
        }

        SPI_I2S_ITConfig(spi, SPI_I2S_IT_TXE, DISABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_RXNE, DISABLE);
        SPI_I2S_ITConfig(spi, SPI_I2S_IT_ERR, DISABLE);

        irq_disable(irq_inx);
        irq_free(irq_inx);
        spi_irq_allocated[bus->bus_id] = FALSE;
    }

    return 0;
}

#endif /* CONFIG_SPI_INTERRUPT */

/**
 * @brief STM32 SPI 驱动操作接口
 */
static const spi_bus_ops_t stm32_spi_ops = {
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

static spi_bus_t spi0_bus;
static uint8_t spi0_rx_mq_pool[SPI0_RX_BUF_SIZE * 1];
static uint8_t spi0_tx_done_mq_pool[SPI0_TX_DONE_SIZE * 1];

#endif /* CONFIG_DRV_SPI_STM32_SPI1 */

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI2)

#define SPI1_RX_BUF_SIZE  CONFIG_SPI_RX_BUF_SIZE
#define SPI1_TX_DONE_SIZE CONFIG_SPI_TX_DONE_QUEUE_SIZE

static spi_bus_t spi1_bus;
static uint8_t spi1_rx_mq_pool[SPI1_RX_BUF_SIZE * 1];
static uint8_t spi1_tx_done_mq_pool[SPI1_TX_DONE_SIZE * 1];

#endif /* CONFIG_DRV_SPI_STM32_SPI2 */

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI3)

#define SPI2_RX_BUF_SIZE  CONFIG_SPI_RX_BUF_SIZE
#define SPI2_TX_DONE_SIZE CONFIG_SPI_TX_DONE_QUEUE_SIZE

static spi_bus_t spi2_bus;
static uint8_t spi2_rx_mq_pool[SPI2_RX_BUF_SIZE * 1];
static uint8_t spi2_tx_done_mq_pool[SPI2_TX_DONE_SIZE * 1];

#endif /* CONFIG_DRV_SPI_STM32_SPI3 */

/* ================================================================
 * GPIO 初始化辅助
 * ================================================================ */

/**
 * @brief 初始化 SPI1 GPIO 引脚
 *
 * SPI1: PA5(SCK), PA6(MISO), PA7(MOSI), PA4(NSS) — AF5
 */
static void spi1_gpio_init(void)
{
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);

    gpio_config_pin(GPIOA, GPIO_PinSource5, GPIO_AF_SPI1, GPIO_OType_PP);  /* SCK  */
    gpio_config_pin(GPIOA, GPIO_PinSource6, GPIO_AF_SPI1, GPIO_OType_PP);  /* MISO */
    gpio_config_pin(GPIOA, GPIO_PinSource7, GPIO_AF_SPI1, GPIO_OType_PP);  /* MOSI */
    gpio_config_pin(GPIOA, GPIO_PinSource4, GPIO_AF_SPI1, GPIO_OType_PP);  /* NSS  */
}

/**
 * @brief 初始化 SPI2 GPIO 引脚
 *
 * SPI2: PB13(SCK), PB14(MISO), PB15(MOSI), PB12(NSS) — AF5
 */
static void spi2_gpio_init(void)
{
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB, ENABLE);

    gpio_config_pin(GPIOB, GPIO_PinSource13, GPIO_AF_SPI2, GPIO_OType_PP); /* SCK  */
    gpio_config_pin(GPIOB, GPIO_PinSource14, GPIO_AF_SPI2, GPIO_OType_PP); /* MISO */
    gpio_config_pin(GPIOB, GPIO_PinSource15, GPIO_AF_SPI2, GPIO_OType_PP); /* MOSI */
    gpio_config_pin(GPIOB, GPIO_PinSource12, GPIO_AF_SPI2, GPIO_OType_PP); /* NSS  */
}

/**
 * @brief 初始化 SPI3 GPIO 引脚
 *
 * SPI3: PB3(SCK), PB4(MISO), PB5(MOSI), PA15(NSS) — AF6
 */
static void spi3_gpio_init(void)
{
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB, ENABLE);
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);

    gpio_config_pin(GPIOB, GPIO_PinSource3,  GPIO_AF_SPI3, GPIO_OType_PP); /* SCK  */
    gpio_config_pin(GPIOB, GPIO_PinSource4,  GPIO_AF_SPI3, GPIO_OType_PP); /* MISO */
    gpio_config_pin(GPIOB, GPIO_PinSource5,  GPIO_AF_SPI3, GPIO_OType_PP); /* MOSI */
    gpio_config_pin(GPIOA, GPIO_PinSource15, GPIO_AF_SPI3, GPIO_OType_PP); /* NSS  */
}

/* ================================================================
 * 单个总线初始化
 * ================================================================ */

/**
 * @brief 初始化单个 SPI 总线（通用）
 */
static void spi_bus_init_one(spi_bus_t *bus, int bus_id, const char *name,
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
    /* 初始化消息队列 */
    (void)mq_init(&bus->rx_mq, rx_pool, rx_pool_size,
                  rx_pool_size, 1);
    (void)mq_init(&bus->tx_done_mq, tx_done_pool, tx_done_pool_size,
                  tx_done_pool_size, 1);
#else
    (void)rx_pool;
    (void)rx_pool_size;
    (void)tx_done_pool;
    (void)tx_done_pool_size;
#endif

    /* 注册总线（spi_bus_register 内部完成 chardev 注册） */
    spi_bus_register(bus);
}

/* ================================================================
 * 自动初始化入口
 * ================================================================ */

/**
 * @brief STM32 SPI 驱动总初始化
 *
 * 对所有 Kconfig 启用的 SPI 总线进行初始化。
 * 使用 INIT_HIGH_HAD（103）级别，早于 spi_core_init（104），
 * 确保总线在 chardev 注册前已创建。
 */
static void spi_stm32_init(void)
{

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI1)
    spi1_gpio_init();
    spi_bus_init_one(&spi0_bus, 0, "spi0", SPI1,
                      spi0_rx_mq_pool, sizeof(spi0_rx_mq_pool),
                      spi0_tx_done_mq_pool, sizeof(spi0_tx_done_mq_pool));
#endif

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI2)
    spi2_gpio_init();
    spi_bus_init_one(&spi1_bus, 1, "spi1", SPI2,
                      spi1_rx_mq_pool, sizeof(spi1_rx_mq_pool),
                      spi1_tx_done_mq_pool, sizeof(spi1_tx_done_mq_pool));
#endif

#if IS_ENABLED(CONFIG_DRV_SPI_STM32_SPI3)
    spi3_gpio_init();
    spi_bus_init_one(&spi2_bus, 2, "spi2", SPI3,
                      spi2_rx_mq_pool, sizeof(spi2_rx_mq_pool),
                      spi2_tx_done_mq_pool, sizeof(spi2_tx_done_mq_pool));
#endif
}

INIT_HIGH_HAD(spi_stm32_init);
