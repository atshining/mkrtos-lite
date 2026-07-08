/**
 * @file uart.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F2xx UART 字符设备驱动 — 多实例、中断 TX、gpio_core 集成
 * @version 0.4
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 支持 USART1/2/3，每个通过 Kconfig 独立启用，暴露为 /dev/uartN。
 * GPIO 引脚配置通过 gpio_core 子系统，在 open() 时延迟完成。
 * RX 始终使用中断驱动（消息队列），TX 默认为忙等轮询，
 * 可通过 ioctl 切换到中断驱动 TX（需 CONFIG_UART_INTERRUPT_TX）。
 *
 * 并发模型:
 *  - 框架层 (chardev.c) 在 write/read 路径上不持锁，驱动可安全睡眠。
 *  - 框架层在 ioctl 路径上持有 dev->lock spinlock，ioctl 回调不可睡眠。
 *  - ISR 中通过 mk_mq_send_from_isr / mk_sem_post_from_isr 与线程通信。
 */
#include <chardev.h>
#include <gpio_core.h>
#include <irq.h>
#include <message_queue.h>
#include <semaphore.h>
#include <uart.h>
#include <auto_call.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <util.h>

/* 设备树端口使能 — 替代 Kconfig 端口选项 */

/* HardTree */
#define MK_HT_COMPAT  st_stm32_usart
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#include "htree/mk_ht_pinctrl.h"
#include <uaccess.h>
#include <atomics.h>

#include <stm32f2xx_usart.h>
#include <stm32f2xx_rcc.h>
#include <misc.h>

/* ================================================================
 * IRQ 索引（0-based NVIC 号）
 * ================================================================ */

#define USART1_IRQ_INX  37
#define USART2_IRQ_INX  38
#define USART3_IRQ_INX  39

/* 从设备树检测是否启用中断 TX（任意 USART 实例有 interrupt-tx 属性即启用） */
/* 设备树 interrupt-tx 属性检测: 用 MK_HT_NODE_HAS_PROP 替代 MK_HT_DRIVER_HAS_PROP */
#define __UART_INTR_TX_0 MK_HT_NODE_HAS_PROP(MK_HT_DRIVER(0), interrupt_tx)
#define __UART_INTR_TX_1 MK_HT_NODE_HAS_PROP(MK_HT_DRIVER(1), interrupt_tx)
#define __UART_INTR_TX_2 MK_HT_NODE_HAS_PROP(MK_HT_DRIVER(2), interrupt_tx)
#if (MK_HT_DRIVER_NUM() > 0 && __UART_INTR_TX_0) \
    || (MK_HT_DRIVER_NUM() > 1 && __UART_INTR_TX_1) \
    || (MK_HT_DRIVER_NUM() > 2 && __UART_INTR_TX_2)
#define UART_INTR_TX_ENABLED 1
#else
#define UART_INTR_TX_ENABLED 0
#endif

/* ================================================================
 * 默认 UART 硬件配置 — 从设备树 HTS 获取，编译时常量
 * ================================================================ */

/*
 * 缓冲区大小从 per-USART 设备树属性获取，不再使用 Kconfig 全局值。
 * 设备树: tx-buf-size = <256>; rx-buf-size = <256>;
 */
#define MK_UART_RX_BUF_SIZE(_id)   MK_HT_DRIVER_PROP_ELEM_OR(_id, rx_buf_size, 0, 0, 256)
#define MK_UART_TX_BUF_SIZE(_id)   MK_HT_DRIVER_PROP_ELEM_OR(_id, tx_buf_size, 0, 0, 256)

/*
 * 每实例默认配置宏（编译时从 HTS 展开）。
 * parity: 0=none, 1=odd, 2=even
 */
#define MK_UART_PER_INST_CONFIG(_id) \
    (mk_uart_config_t){ \
        .baudrate  = MK_HT_DRIVER_PROP_ELEM_OR(_id, current_speed, 0, 0, 115200), \
        .word_len  = USART_WordLength_8b, \
        .stop_bits = USART_StopBits_1, \
        .parity    = (MK_HT_DRIVER_PROP_ELEM_OR(_id, parity, 0, 0, 0) == 1 \
                        ? USART_Parity_Odd \
                        : MK_HT_DRIVER_PROP_ELEM_OR(_id, parity, 0, 0, 0) == 2 \
                            ? USART_Parity_Even : USART_Parity_No), \
        .flow_ctrl = USART_HardwareFlowControl_None, \
    }

/* ================================================================
 * UART 设备结构体
 * ================================================================ */

typedef struct uart_dev {
    int id;                          /**< 0=USART1, 1=USART2, 2=USART3 */
    const char *name;                /**< "uart0", "uart1", "uart2" */
    mk_chardev_t dev;                /**< 嵌入式字符设备 */
    USART_TypeDef *usart;            /**< 硬件基址 */
    int irq_inx;                     /**< NVIC 中断号 */
    mk_uart_config_t cur_config;     /**< 当前配置（与硬件同步） */
    /* GPIO 引脚描述（通过 gpio_core 子系统配置） */
    const mk_uart_pin_desc_t *pins;  /**< TX+RX 引脚描述数组 */
    int pin_count;                   /**< 引脚数量（始终为 2） */

    /* --- RX 路径 --- */
    mk_message_queue_t rx_mq;        /**< 接收消息队列 */
    uint8_t *rx_mq_pool;             /**< RX 缓冲区内存池 */
    int rx_buf_size;                 /**< RX 缓冲区大小（来自设备树） */

    /* --- TX 中断模式 --- */
    bool_t irq_mode;                 /**< TRUE = 中断驱动 TX 激活 */
#if UART_INTR_TX_ENABLED
    mk_semaphore_t tx_done;          /**< TX 完成信号量 */
    uint8_t *tx_buf;                 /**< TX 环形缓冲区 */
    volatile int tx_head;            /**< ISR 读取位置 */
    volatile int tx_tail;            /**< write() 写入位置 */
    volatile int tx_count;           /**< 缓冲区中待发送字节数 */
    int tx_buf_size;                 /**< TX 缓冲区大小（来自设备树） */
#endif

    /* --- 状态标志 --- */
    bool_t irq_allocated;            /**< IRQ 是否已分配 */
    bool_t hw_configured;            /**< 硬件（GPIO + 时钟 + USART）是否已配置 */
    int flags;                       /**< 打开标志 (O_NONBLOCK 等) */
} uart_dev_t;

/* ================================================================
 * 各 USART 引脚描述表（通过 gpio_core 子系统配置）
 * ================================================================ */

/* 引脚表从设备树 pinctrl-0 自动生成
 * pinctrl-0: <chip_id pin af chip_id pin af>
 * TX: [0]=chip_id, [1]=pin, [2]=af; RX: [3]=chip_id, [4]=pin, [5]=af */
#define MK_UART_PINS_DECLARE(_id) \
    static const mk_uart_pin_desc_t MK_CAT(uart_pins_, _id)[] = { \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 0), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 1),  /* TX pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 2) },/* TX af */  \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 3), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 4),  /* RX pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 5) },/* RX af */  \
    }
MK_HT_DRIVER_FOREACH(MK_UART_PINS_DECLARE);

/* ================================================================
 * GPIO 引脚配置（通过 gpio_core 子系统）
 * ================================================================ */

/**
 * @brief 通过 GPIO 子系统配置 UART 的 TX/RX 引脚
 *
 * 在 uart_open() 中调用，此时 GPIO 芯片已由 MK_INIT_HIGH_HAD 注册完毕。
 * 参照 SPI 驱动的 spi_gpio_configure_pins() 模式。
 *
 * @param pins      引脚描述数组
 * @param pin_count 引脚数量（通常为 2）
 * @return 0 成功，负值失败
 */
static int uart_gpio_configure_pins(const mk_uart_pin_desc_t *pins, int pin_count)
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
        cfg.pupd  = 0x01; /* GPIO_PuPd_UP */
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
 * USART 时钟控制
 * ================================================================ */

/**
 * @brief 使能指定 USART 的 RCC 时钟
 */
static void uart_rcc_clock_enable(int id)
{
    switch (id)
    {
    case 0: /* USART1: APB2 */
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);
        break;
    case 1: /* USART2: APB1 */
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART2, ENABLE);
        break;
    case 2: /* USART3: APB1 */
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART3, ENABLE);
        break;
    default:
        break;
    }
}

/**
 * @brief 禁用指定 USART 的 RCC 时钟
 */
static void uart_rcc_clock_disable(int id)
{
    switch (id)
    {
    case 0:
        RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, DISABLE);
        break;
    case 1:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART2, DISABLE);
        break;
    case 2:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART3, DISABLE);
        break;
    default:
        break;
    }
}

/* ================================================================
 * 硬件配置
 * ================================================================ */

/**
 * @brief 应用 UART 配置到硬件
 *
 * 在禁用 USART 进行重配置前，先保存 DR 中已就绪的接收字节，
 * 避免 USART_Init 内部的 USART_DeInit 重置 SR/DR 导致数据丢失。
 *
 * 调用者需确保硬件已初始化（时钟已使能）。
 *
 * @param dev UART 设备指针
 * @param cfg 新配置
 */
static void uart_apply_config(uart_dev_t *dev, const mk_uart_config_t *cfg)
{
    USART_TypeDef *usart = dev->usart;
    USART_InitTypeDef init;

    /*
     * 在禁用 USART 重配置前，检查并保存 DR 中可能已就绪的接收字节。
     * 若不读取，USART_Cmd(DISABLE) → USART_Init → USART_DeInit
     * 会重置 SR 和 DR，导致该字节永久丢失。
     *
     * 使用 mk_mq_try_send 非阻塞推入消息队列；若队列满则静默丢弃
     *（与 ISR 中 mk_mq_send_from_isr 的行为一致）。
     */
    if (USART_GetFlagStatus(usart, USART_FLAG_RXNE) != RESET)
    {
        uint8_t ch = (uint8_t)USART_ReceiveData(usart);
        mk_mq_try_send(&dev->rx_mq, &ch);
    }

    USART_Cmd(usart, DISABLE);

    USART_StructInit(&init);
    init.USART_BaudRate            = cfg->baudrate;
    init.USART_WordLength          = cfg->word_len;
    init.USART_StopBits            = cfg->stop_bits;
    init.USART_Parity              = cfg->parity;
    init.USART_HardwareFlowControl = cfg->flow_ctrl;
    init.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(usart, &init);

    USART_Cmd(usart, ENABLE);

    /* 同步保存当前配置 */
    dev->cur_config = *cfg;
}

/* ================================================================
 * UART 中断处理
 * ================================================================ */

/**
 * @brief UART 通用中断处理函数
 *
 * 处理 RXNE（接收数据就绪）、TXE（发送缓冲区空，仅中断模式）、
 * 以及错误标志（ORE/FE/PE/NE）。
 *
 * RX 路径：字节 → mk_mq_send_from_isr → mk_chardev_poll_notify
 * TX 路径（中断模式）：从 tx_buf 取字节 → USART_SendData → 发完后 post semaphore
 */
static void uart_irq_handler(mk_irq_entry_t *irq)
{
    uart_dev_t *dev = (uart_dev_t *)irq->priv;
    USART_TypeDef *usart = dev->usart;

    (void)irq;

    /* ---- RXNE: 接收数据就绪 ---- */
    if (USART_GetFlagStatus(usart, USART_FLAG_RXNE) != RESET)
    {
        uint8_t ch = (uint8_t)USART_ReceiveData(usart);

        /* 通过消息队列发送字节到读侧。mq 满时返回 -EAGAIN，静默丢弃 */
        mk_mq_send_from_isr(&dev->rx_mq, &ch);

        /* 通知 poll() 等待者有数据到达 */
        if (mk_chardev_poll_notify(&dev->dev))
        {
            mk_thread_schedule_defer();
        }
    }

    /* ---- 错误标志处理 ---- */
    {
        /* 检查 ORE (溢出)、FE (帧错误)、PE (校验错误)、NE (噪声错误) */
        uint16_t error_mask = USART_FLAG_ORE | USART_FLAG_FE |
                              USART_FLAG_PE | USART_FLAG_NE;

        if (USART_GetFlagStatus(usart, error_mask) != RESET)
        {
            /*
             * 读取 DR 清除 FE/PE/NE 标志（这些标志需要通过先读 SR 再读 DR 来清除）。
             * 对于 ORE，读取 DR 同样清除。
             * 注意：USART_GetFlagStatus 内部已读 SR，此处读 DR 即可清除。
             */
            (void)USART_ReceiveData(usart);

            /*
             * 再次读取 SR 确保所有需要 SR-read-then-DR-read 序列清除的标志位
             * 已被正确清除。
             */
            (void)usart->SR;
        }
    }

#if UART_INTR_TX_ENABLED
    /* ---- TXE: 发送缓冲区空（仅中断模式） ---- */
    if (dev->irq_mode &&
        USART_GetFlagStatus(usart, USART_FLAG_TXE) != RESET)
    {
        if (dev->tx_count > 0)
        {
            /* 从 TX 环形缓冲区取下一个字节发送 */
            USART_SendData(usart, dev->tx_buf[dev->tx_head]);
            dev->tx_head = (dev->tx_head + 1) % dev->tx_buf_size;
            dev->tx_count--;

            if (dev->tx_count == 0)
            {
                /* 所有数据已发送 —— 禁用 TXE 中断，唤醒写线程 */
                USART_ITConfig(usart, USART_IT_TXE, DISABLE);
                mk_sem_post_from_isr(&dev->tx_done);

                /* 通知 POLLOUT 等待者 TX 缓冲区已空闲 */
                if (mk_chardev_poll_notify(&dev->dev))
                {
                    mk_thread_schedule_defer();
                }
            }
        }
        else
        {
            /*
             * tx_count == 0 但 TXE 中断仍使能的异常情况 ——
             * 防御性禁用 TXE 中断。
             */
            USART_ITConfig(usart, USART_IT_TXE, DISABLE);
        }
    }
#else
    (void)dev;
#endif /* UART_INTR_TX */
}

/* ================================================================
 * UART 硬件初始化与去初始化
 * ================================================================ */

/**
 * @brief 初始化 UART 硬件（GPIO + 时钟 + USART + IRQ）
 *
 * 在首次 open() 时调用（延迟初始化，避免与 GPIO 子系统初始化顺序冲突）。
 *
 * @return 0 成功，负值失败
 */
static int uart_hw_init(uart_dev_t *dev)
{
    USART_TypeDef *usart = dev->usart;
    int ret;

    if (!usart)
    {
        return -EINVAL;
    }

    /* 1. 通过 GPIO 子系统配置 TX/RX 引脚 */
    if (dev->pins && dev->pin_count > 0)
    {
        ret = uart_gpio_configure_pins(dev->pins, dev->pin_count);
        if (ret < 0)
        {
            return ret;
        }
    }

    /* 2. 使能 USART 外设时钟 */
    uart_rcc_clock_enable(dev->id);

    /* 3. 应用上次保存的硬件配置（或默认配置，若为首次初始化） */
    uart_apply_config(dev, &dev->cur_config);

    /* 4. 分配并注册 IRQ */
    if (!mk_irq_alloc(dev->irq_inx, dev, uart_irq_handler))
    {
        uart_rcc_clock_disable(dev->id);
        return -EBUSY;
    }
    dev->irq_allocated = TRUE;

    /* 5. 使能 USART 接收中断 (RXNE) */
    USART_ITConfig(usart, USART_IT_RXNE, ENABLE);

    /* 6. 使能 NVIC 中的 USART 中断 */
    mk_irq_enable(dev->irq_inx);

    dev->hw_configured = TRUE;

    return 0;
}

/**
 * @brief 去初始化 UART 硬件
 *
 * 在 close() 时调用，释放所有硬件资源。
 */
static void uart_hw_deinit(uart_dev_t *dev)
{
    USART_TypeDef *usart = dev->usart;

    if (!usart || !dev->hw_configured)
    {
        return;
    }

    /* 1. 若中断 TX 模式，先停止 TX */
#if UART_INTR_TX_ENABLED
    if (dev->irq_mode)
    {
        USART_ITConfig(usart, USART_IT_TXE, DISABLE);
        dev->tx_count = 0;
        dev->tx_head = 0;
        dev->tx_tail = 0;
        /* 唤醒任何等待中的写线程 */
        mk_sem_post(&dev->tx_done);
    }
#endif

    /* 2. 禁用 USART 外设 */
    USART_Cmd(usart, DISABLE);

    /* 3. 禁用所有 USART 中断 */
    USART_ITConfig(usart, USART_IT_RXNE, DISABLE);
    USART_ITConfig(usart, USART_IT_TXE, DISABLE);

    /* 4. 释放 IRQ */
    if (dev->irq_allocated)
    {
        mk_irq_disable(dev->irq_inx);
        mk_irq_free(dev->irq_inx);
        dev->irq_allocated = FALSE;
    }

    /* 5. 禁用 USART 时钟 */
    uart_rcc_clock_disable(dev->id);

    dev->hw_configured = FALSE;
}

/* ================================================================
 * chardev 操作接口实现
 * ================================================================ */

/**
 * @brief UART 打开操作
 *
 * 首次打开时执行硬件延迟初始化（GPIO 配置 → 时钟使能 → USART 配置 → IRQ 分配）。
 * 后续打开仅记录 flags。
 */
static int uart_open(void *priv, int flags)
{
    uart_dev_t *dev = (uart_dev_t *)priv;

    if (!dev || !dev->usart)
    {
        return -EINVAL;
    }

    /* 延迟硬件初始化（首次 open 时） */
    if (!dev->hw_configured)
    {
        int ret = uart_hw_init(dev);
        if (ret < 0)
        {
            return ret;
        }
    }

    /*
     * 硬件初始化成功后记录 flags。chardev 框架层 open_count 已保证
     * 本函数仅在首次打开时被调用，无需驱动层重复计数。
     */
    dev->flags = flags;

    return 0;
}

/**
 * @brief UART 关闭操作
 *
 * 先禁用 RXNE 中断防止 ISR 竞态，再排空接收缓冲区。
 * 若为中断 TX 模式，停止 TX 并唤醒等待线程。
 * 最后释放硬件资源（USART、IRQ、时钟）。
 */
static int uart_close(void *priv)
{
    uart_dev_t *dev = (uart_dev_t *)priv;
    USART_TypeDef *usart;
    uint8_t dummy;

    if (!dev)
    {
        return -EINVAL;
    }

    /*
     * chardev 框架层 open_count 已保证此函数仅在最后一次关闭时调用，
     * 无需驱动层重复引用计数检查。直接释放硬件。
     */
    usart = dev->usart;

    /*
     * 先禁用 RXNE 中断，阻止 ISR 在排空期间推送新数据。
     * 即使 ISR 正在执行，Cortex-M 保证其运行完毕后 RXNEIE 已清零，
     * 不会再产生新的 RXNE 中断。
     */
    if (usart && dev->hw_configured)
    {
        USART_ITConfig(usart, USART_IT_RXNE, DISABLE);
    }

    /*
     * 排空消息队列。由于 RXNE 已禁用，此后的数据均来自：
     * 1. 禁用前已在队列中的数据
     * 2. 禁用时可能正在执行的 ISR 推入的最后一个字节
     * 不会再有新数据进入。
     */
    while (mk_mq_recv_timeout_ns(&dev->rx_mq, &dummy, 0) > 0)
    {
    }

    /* 去初始化硬件（禁用 USART、释放 IRQ、关闭时钟） */
    uart_hw_deinit(dev);

    dev->flags = 0;

    return 0;
}

/* ================================================================
 * TX 路径
 * ================================================================ */

/**
 * @brief UART 写操作 — 轮询模式（busy-wait）
 *
 * 与原实现行为一致：逐字节忙等 TXE，最后等 TC。
 * 兼容 console 层在持有 spinlock 时调用的场景。
 */
static int uart_write_poll(USART_TypeDef *usart, const uint8_t *buf,
                           size_t len, int flags)
{
    size_t i;

    if (flags & O_NONBLOCK)
    {
        /* 非阻塞写：仅尝试发送 1 字节 */
        if (USART_GetFlagStatus(usart, USART_FLAG_TXE) == RESET)
        {
            return -EAGAIN;
        }
        USART_SendData(usart, buf[0]);
        return 1;
    }

    /* 阻塞写：逐字节轮询发送 */
    for (i = 0; i < len; i++)
    {
        while (USART_GetFlagStatus(usart, USART_FLAG_TXE) == RESET)
        {
        }
        USART_SendData(usart, buf[i]);
    }

    /* 等待最后一个字节物理发送完成 */
    while (USART_GetFlagStatus(usart, USART_FLAG_TC) == RESET)
    {
    }

    return (int)len;
}

#if UART_INTR_TX_ENABLED
/**
 * @brief UART 写操作 — 中断模式（ISR 驱动 TX）
 *
 * 将数据拷贝到 TX 环形缓冲区，使能 TXE 中断，ISR 逐字节发送。
 * 阻塞模式：等待全部数据发送完成（通过 tx_done 信号量）。
 * 非阻塞模式：拷贝尽可能多的数据后立即返回。
 */
static int uart_write_irq(USART_TypeDef *usart, uart_dev_t *dev,
                          const uint8_t *buf, size_t len, int flags)
{
    int total = 0;
    int buf_size = dev->tx_buf_size;

    if (flags & O_NONBLOCK)
    {
        /* 非阻塞路径：拷贝能容纳的字节，立即返回 */
        USART_ITConfig(usart, USART_IT_TXE, DISABLE);

        if (dev->tx_count >= buf_size)
        {
            USART_ITConfig(usart, USART_IT_TXE, ENABLE);
            return -EAGAIN;
        }

        while (total < (int)len && dev->tx_count < buf_size)
        {
            dev->tx_buf[dev->tx_tail] = buf[total];
            dev->tx_tail = (dev->tx_tail + 1) % buf_size;
            dev->tx_count++;
            total++;
        }

        USART_ITConfig(usart, USART_IT_TXE, ENABLE);
        return total;
    }

    /* 阻塞路径：分块拷贝，等待 ISR 排空后继续，直到全部数据入队并发送完成 */
    while (total < (int)len)
    {
        int space;
        int chunk;

        /* 禁用 TXE 中断，安全访问环形缓冲区共享变量 */
        USART_ITConfig(usart, USART_IT_TXE, DISABLE);

        space = buf_size - dev->tx_count;
        chunk = (int)len - total;
        if (chunk > space)
        {
            chunk = space;
        }

        while (chunk > 0)
        {
            dev->tx_buf[dev->tx_tail] = buf[total];
            dev->tx_tail = (dev->tx_tail + 1) % buf_size;
            dev->tx_count++;
            total++;
            chunk--;
        }

        /* 使能 TXE 中断，ISR 开始（或继续）发送 */
        USART_ITConfig(usart, USART_IT_TXE, ENABLE);

        if (total >= (int)len)
        {
            break;
        }

        /* 缓冲区满，等待 ISR 排空 */
        {
            int ret = mk_sem_wait(&dev->tx_done);
            if (ret < 0)
            {
                /*
                 * 被中断或错误 —— 返回已入队的字节数。
                 * 已在缓冲区中的数据将继续由 ISR 发送。
                 */
                return total;
            }
        }
    }

    /* 等待最后一批数据发送完成 */
    if (dev->tx_count > 0)
    {
        mk_sem_wait(&dev->tx_done);
    }

    return total;
}
#endif /* UART_INTR_TX */

/**
 * @brief UART 写操作 — 根据 TX 模式分发
 */
static int uart_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    uart_dev_t *dev = (uart_dev_t *)priv;
    USART_TypeDef *usart;

    if (!dev || !buf)
    {
        return -EINVAL;
    }

    usart = dev->usart;
    if (!usart)
    {
        return -EINVAL;
    }

#if UART_INTR_TX_ENABLED
    if (dev->irq_mode)
    {
        return uart_write_irq(usart, dev, buf, len, flags);
    }
#endif

    return uart_write_poll(usart, buf, len, flags);
}

/* ================================================================
 * RX 路径
 * ================================================================ */

/**
 * @brief UART 读操作 — 支持阻塞/非阻塞模式
 *
 * 阻塞模式：mk_mq_recv 阻塞等待首字节，然后非阻塞批量读取后续字节。
 * 非阻塞模式：mk_mq_recv_timeout_ns(0) 非阻塞尝试读取，无数据立即返回。
 *
 * 并发保护由消息队列内部 cpulock 提供。
 */
static int uart_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    uart_dev_t *dev = (uart_dev_t *)priv;
    size_t count = 0;

    if (!dev || !buf)
    {
        return -EINVAL;
    }

    if (flags & O_NONBLOCK)
    {
        /* 非阻塞路径：循环尝试接收，无数据时立即返回 */
        while (count < len)
        {
            ssize_t ret = mk_mq_recv_timeout_ns(&dev->rx_mq,
                                                buf + count, 0);
            if (ret <= 0)
            {
                break;
            }
            count++;
        }
        return (int)count;
    }

    /* 阻塞路径：先等待至少 1 字节到达 */
    {
        ssize_t ret = mk_mq_recv(&dev->rx_mq, buf);
        if (ret < 0)
        {
            return (int)ret;
        }
        count = 1;

        /* 批量读取后续已有数据（非阻塞） */
        while (count < len)
        {
            ret = mk_mq_recv_timeout_ns(&dev->rx_mq, buf + count, 0);
            if (ret <= 0)
            {
                break;
            }
            count++;
        }
    }

    return (int)count;
}

/* ================================================================
 * ioctl
 * ================================================================ */

/**
 * @brief UART ioctl 操作
 *
 * 支持的命令:
 *   MK_UART_IOC_SET_BAUDRATE - 设置波特率
 *   MK_UART_IOC_GET_BAUDRATE - 获取波特率
 *   MK_UART_IOC_SET_CONFIG   - 设置完整配置
 *   MK_UART_IOC_GET_CONFIG   - 获取完整配置
 *   MK_UART_IOC_GET_BUF_INFO - 获取缓冲区信息
 *   MK_UART_IOC_FLUSH_RX     - 清空接收缓冲区
 *   MK_UART_IOC_SET_TX_MODE  - 设置 TX 模式（0=轮询, 1=中断）
 *   MK_UART_IOC_GET_TX_MODE  - 获取 TX 模式
 *
 * 注意：此函数在 chardev 框架持有的 dev->lock spinlock 下运行，不可睡眠。
 */
static int uart_ioctl(void *priv, int cmd, void *arg)
{
    uart_dev_t *dev = (uart_dev_t *)priv;
    USART_TypeDef *usart;

    if (!dev)
    {
        return -EINVAL;
    }

    usart = dev->usart;
    if (!usart)
    {
        return -EINVAL;
    }

    switch (cmd)
    {
    /* ---- 波特率 ---- */
    case MK_UART_IOC_SET_BAUDRATE:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(uint32_t))) return -EFAULT;
        {
            mk_uart_config_t new_cfg = dev->cur_config;
            new_cfg.baudrate = *(const uint32_t *)arg;
            uart_apply_config(dev, &new_cfg);
        }
        return 0;

    case MK_UART_IOC_GET_BAUDRATE:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(uint32_t))) return -EFAULT;
        *(uint32_t *)arg = dev->cur_config.baudrate;
        return 0;

    /* ---- 完整配置 ---- */
    case MK_UART_IOC_SET_CONFIG:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(mk_uart_config_t))) return -EFAULT;
        uart_apply_config(dev,
                         (const mk_uart_config_t *)arg);
        return 0;

    case MK_UART_IOC_GET_CONFIG:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_uart_config_t))) return -EFAULT;
        *(mk_uart_config_t *)arg = dev->cur_config;
        return 0;

    /* ---- 缓冲区信息 ---- */
    case MK_UART_IOC_GET_BUF_INFO:
    {
        mk_uart_buf_info_t *info;

        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(mk_uart_buf_info_t))) return -EFAULT;
        info = (mk_uart_buf_info_t *)arg;
        info->rx_count = (int)mk_mq_get_count(&dev->rx_mq);
        info->rx_size = dev->rx_buf_size;
        return 0;
    }

    case MK_UART_IOC_FLUSH_RX:
    {
        uint8_t dummy;
        while (mk_mq_recv_timeout_ns(&dev->rx_mq, &dummy, 0) > 0)
        {
        }
        return 0;
    }

    /* ---- TX 模式切换 ---- */
#if UART_INTR_TX_ENABLED
    case MK_UART_IOC_SET_TX_MODE:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_READ, arg, sizeof(int))) return -EFAULT;
        {
            int mode = *(const int *)arg;
            if (mode != 0 && mode != 1)
            {
                return -EINVAL;
            }

            if (mode && !dev->irq_mode)
            {
                /* 从轮询切换到中断模式：重置环形缓冲区状态 */
                USART_ITConfig(usart, USART_IT_TXE, DISABLE);
                dev->tx_head = 0;
                dev->tx_tail = 0;
                dev->tx_count = 0;
                dev->irq_mode = TRUE;
            }
            else if (!mode && dev->irq_mode)
            {
                /* 从中断模式切换到轮询：禁用 TXE 中断 */
                USART_ITConfig(usart, USART_IT_TXE, DISABLE);
                dev->tx_count = 0;
                dev->tx_head = 0;
                dev->tx_tail = 0;
                dev->irq_mode = FALSE;
            }
            /* mode == irq_mode: 无操作 */
        }
        return 0;

    case MK_UART_IOC_GET_TX_MODE:
        if (!arg) return -EINVAL;
        if (mk_access_ok(VERIFY_WRITE, arg, sizeof(int))) return -EFAULT;
        *(int *)arg = dev->irq_mode ? 1 : 0;
        return 0;
#endif /* UART_INTR_TX */

    default:
        return -ENOSYS;
    }
}

/* ================================================================
 * poll
 * ================================================================ */

/**
 * @brief UART poll 操作 — 查询设备就绪状态
 *
 * POLLIN:  RX 消息队列中有数据即就绪
 * POLLOUT: 轮询模式下始终就绪；中断模式下 TX 缓冲区有空间即就绪
 */
static int uart_poll(void *priv, int events)
{
    uart_dev_t *dev = (uart_dev_t *)priv;
    int revents = 0;

    if (!dev)
    {
        return POLLERR;
    }

    if (events & POLLIN)
    {
        if (mk_mq_get_count(&dev->rx_mq) > 0)
        {
            revents |= POLLIN;
        }
    }

    if (events & POLLOUT)
    {
#if UART_INTR_TX_ENABLED
        if (dev->irq_mode)
        {
            /* 中断模式：TX 环形缓冲区有空位即就绪 */
            if (dev->tx_count < dev->tx_buf_size)
            {
                revents |= POLLOUT;
            }
        }
        else
#endif
        {
            /* 轮询模式：TX 始终就绪（忙等不会失败） */
            revents |= POLLOUT;
        }
    }

    return revents;
}

/* ================================================================
 * 操作接口表
 * ================================================================ */

static const mk_chardev_ops_t uart_ops = {
    .open  = uart_open,
    .close = uart_close,
    .write = uart_write,
    .read  = uart_read,
    .ioctl = uart_ioctl,
    .poll  = uart_poll,
};

/* ================================================================
 * 各 USART 设备静态实例与缓冲区
 * ================================================================ */

/* 由设备树 MK_HT_DRIVER_FOREACH 展开 — 仅编译 enabled 的实例 */
/* 缓冲区大小从 per-USART 设备树属性获取，编译时常量，无运行时开销 */
#if UART_INTR_TX_ENABLED
#define MK_UART_INST_DECLARE(_id) \
    static uart_dev_t MK_CAT(uart, _id, _dev_data); \
    static uint8_t MK_CAT(uart, _id, _rx_pool)[MK_UART_RX_BUF_SIZE(_id)]; \
    static uint8_t MK_CAT(uart, _id, _tx_buf)[MK_UART_TX_BUF_SIZE(_id)]
#else
#define MK_UART_INST_DECLARE(_id) \
    static uart_dev_t MK_CAT(uart, _id, _dev_data); \
    static uint8_t MK_CAT(uart, _id, _rx_pool)[MK_UART_RX_BUF_SIZE(_id)]
#endif
MK_HT_DRIVER_FOREACH(MK_UART_INST_DECLARE);

/* ================================================================
 * 单个设备初始化
 * ================================================================ */

/**
 * @brief 初始化单个 UART 设备实例
 *
 * 设置设备元数据，初始化 RX 消息队列和 TX 信号量，
 * 注册 chardev。硬件初始化延迟到 open() 时完成。
 */
static void uart_dev_init_one(uart_dev_t *dev, int id, const char *name,
                              USART_TypeDef *usart, int irq_inx,
                              const mk_uart_pin_desc_t *pins, int pin_count,
                              mk_uart_config_t cfg,
                              uint8_t *rx_pool, size_t rx_pool_size
#if UART_INTR_TX_ENABLED
                              , uint8_t *tx_buf, int tx_buf_size
#endif
                              )
{
    dev->id       = id;
    dev->name     = name;
    dev->usart    = usart;
    dev->irq_inx  = irq_inx;
    dev->pins     = pins;
    dev->pin_count = pin_count;
    dev->cur_config = cfg;
    dev->irq_mode = FALSE;
    dev->irq_allocated = FALSE;
    dev->hw_configured = FALSE;
    dev->flags    = 0;
    dev->rx_mq_pool = rx_pool;
    dev->rx_buf_size = (int)rx_pool_size;

    /* 嵌入式 chardev 初始化 */
    dev->dev.name = name;
    dev->dev.priv = dev;
    dev->dev.ops  = &uart_ops;

    /* 初始化 RX 消息队列（每消息 1 字节，FIFO 环形缓冲，ISR 安全） */
    (void)mk_mq_init(&dev->rx_mq, rx_pool, rx_pool_size,
                  rx_pool_size, 1);

#if UART_INTR_TX_ENABLED
    dev->tx_buf      = tx_buf;
    dev->tx_buf_size = tx_buf_size;
    dev->tx_head     = 0;
    dev->tx_tail     = 0;
    dev->tx_count    = 0;
    mk_sem_init(&dev->tx_done, 0, 1);
#endif

    /* 注册字符设备 */
    mk_chardev_register(&dev->dev);
}

/* ================================================================
 * 驱动总初始化入口
 * ================================================================ */

/**
 * @brief UART 驱动初始化（MK_INIT_HIGH_HAD, 优先级 103）
 *
 * 仅注册各 USART 的 chardev 实例。GPIO 引脚和 USART 硬件初始化
 * 延迟到首次 open() 时完成，以避免与 GPIO 子系统的初始化顺序冲突。
 */
static void uart_init(void)
{
#if UART_INTR_TX_ENABLED
#define MK_UART_INIT_ONE(_id) \
    uart_dev_init_one(&MK_CAT(uart, _id, _dev_data), _id, \
        "uart" MK_STR(_id), \
        (USART_TypeDef *)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0), \
        (int)MK_HT_DRIVER_PROP_ELEM(_id, irq, 0, 0), \
        MK_CAT(uart_pins_, _id), (int)ARRARY_LEN(MK_CAT(uart_pins_, _id)), \
        MK_UART_PER_INST_CONFIG(_id), \
        MK_CAT(uart, _id, _rx_pool), sizeof(MK_CAT(uart, _id, _rx_pool)), \
        MK_CAT(uart, _id, _tx_buf), MK_UART_TX_BUF_SIZE(_id))
#else
#define MK_UART_INIT_ONE(_id) \
    uart_dev_init_one(&MK_CAT(uart, _id, _dev_data), _id, \
        "uart" MK_STR(_id), \
        (USART_TypeDef *)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0), \
        (int)MK_HT_DRIVER_PROP_ELEM(_id, irq, 0, 0), \
        MK_CAT(uart_pins_, _id), (int)ARRARY_LEN(MK_CAT(uart_pins_, _id)), \
        MK_UART_PER_INST_CONFIG(_id), \
        MK_CAT(uart, _id, _rx_pool), sizeof(MK_CAT(uart, _id, _rx_pool)))
#endif
    MK_HT_DRIVER_FOREACH(MK_UART_INIT_ONE);
}

MK_INIT_HIGH_HAD(uart_init);
