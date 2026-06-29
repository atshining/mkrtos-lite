/**
 * @file uart.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F205 USART1 字符设备驱动（中断接收 + ioctl 配置）
 * @version 0.3
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <chardev.h>
#include <irq.h>
#include <message_queue.h>
#include <uart.h>
#include <auto_call.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>

#include <stm32f2xx_usart.h>
#include <stm32f2xx_gpio.h>
#include <stm32f2xx_rcc.h>
#include <misc.h>

/**
 * @brief USART1 在 IRQ 表中的索引
 *
 * entry_handler 通过 IPSR(53) - CONFIG_USER_ISR_START_NO(16) = 37 分发，
 * 此索引为 0-based IRQ 号，不需要再减偏移。
 */
#define UART1_IRQ_INX 37

/**
 * @brief 接收消息队列配置
 *
 * 每个消息为 1 字节，最大 128 条（128 字节环形缓冲区）。
 * 无消息头开销，槽位大小即为 msg_size。
 */
#define UART_RX_MSG_SIZE  1
#define UART_RX_MAX_MSGS  128
#define UART_RX_POOL_SIZE (UART_RX_MAX_MSGS * UART_RX_MSG_SIZE)

/**
 * @brief UART 设备私有数据
 */
typedef struct uart_priv
{
    USART_TypeDef *usart;    //!< 硬件基址
    int flags;               //!< 打开标志（O_NONBLOCK 等）
} uart_priv_t;

/**
 * @brief 接收消息队列及其内存池（静态分配）
 */
static mk_message_queue_t uart_rx_mq;
static uint8_t uart_rx_mq_pool[UART_RX_POOL_SIZE];

/**
 * @brief UART 设备私有数据
 */
static uart_priv_t uart0_priv;

/**
 * @brief 当前 UART 配置（与硬件保持同步）
 */
static mk_uart_config_t uart_cur_config;

/**
 * @brief UART 设备实例（前向声明，ISR 中 poll 通知需要引用）
 */
static mk_chardev_t uart0_dev;

/**
 * @brief UART 中断处理函数
 *
 * 在中断上下文中被调用，读取 USART1 接收到的数据并通过消息队列传递给读侧
 */
static void uart_irq_handler(mk_irq_entry_t *irq)
{
    USART_TypeDef *usart = (USART_TypeDef *)irq->priv;

    (void)irq;

    /* 检查 RXNE（接收数据寄存器非空）中断 */
    if (USART_GetFlagStatus(usart, USART_FLAG_RXNE) != RESET)
    {
        uint8_t ch = (uint8_t)USART_ReceiveData(usart);

        /* 通过消息队列发送字节到读侧。
         * mq 满时返回 -EAGAIN，静默丢弃数据（环形缓冲区已满）。 */
        mk_mq_send_from_isr(&uart_rx_mq, &ch);

        /* 通知 poll() 等待者有数据到达 */
        if (mk_chardev_poll_notify(&uart0_dev))
        {
            /* 唤醒的线程优先级更高，延迟到 PendSV 做上下文切换 */
            mk_thread_schedule_defer();
        }

        /* 检查并清除溢出错误 */
        if (USART_GetFlagStatus(usart, USART_FLAG_ORE) != RESET)
        {
            (void)USART_ReceiveData(usart); /* 读取 DR 清除 ORE */
        }
    }
}

/**
 * @brief 应用 UART 配置到硬件
 *
 * 临时禁用 UART，应用新配置后重新使能
 */
static void uart_apply_config(USART_TypeDef *usart, const mk_uart_config_t *cfg)
{
    USART_InitTypeDef init;

    USART_Cmd(usart, DISABLE);

    USART_StructInit(&init);
    init.USART_BaudRate = cfg->baudrate;
    init.USART_WordLength = cfg->word_len;
    init.USART_StopBits = cfg->stop_bits;
    init.USART_Parity = cfg->parity;
    init.USART_HardwareFlowControl = cfg->flow_ctrl;
    init.USART_Mode = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(usart, &init);

    USART_Cmd(usart, ENABLE);

    /* 同步保存当前配置 */
    uart_cur_config = *cfg;
}

/**
 * @brief UART 写操作 - 支持阻塞/非阻塞模式
 *
 * 阻塞模式：逐字节轮询发送，等待 TXE 和 TC 标志
 * 非阻塞模式：检查 TXE，若忙返回 -EAGAIN，否则发送 1 字节
 */
static int uart_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    uart_priv_t *uart_priv = (uart_priv_t *)priv;
    USART_TypeDef *usart;
    size_t i;

    if (!uart_priv || !buf)
    {
        return -EINVAL;
    }

    usart = uart_priv->usart;
    if (!usart)
    {
        return -EINVAL;
    }

    if (flags & O_NONBLOCK)
    {
        /* 非阻塞写：仅尝试发送 1 字节，TX 忙时立即返回 -EAGAIN */
        if (USART_GetFlagStatus(usart, USART_FLAG_TXE) == RESET)
        {
            return -EAGAIN;
        }
        USART_SendData(usart, buf[0]);
        return 1;
    }

    /* 阻塞写：逐字节轮询发送（保持原有行为） */
    for (i = 0; i < len; i++)
    {
        while (USART_GetFlagStatus(usart, USART_FLAG_TXE) == RESET)
        {
        }
        USART_SendData(usart, buf[i]);
    }

    while (USART_GetFlagStatus(usart, USART_FLAG_TC) == RESET)
    {
    }

    return (int)len;
}

/**
 * @brief UART 读操作 - 支持阻塞/非阻塞模式
 *
 * 阻塞模式：mk_mq_recv 阻塞等待首字节，然后非阻塞批量读取后续字节。
 * 非阻塞模式：mk_mq_recv_timeout_ns(0) 非阻塞尝试读取，无数据立即返回。
 *
 * 并发保护由消息队列内部 cpulock 提供，无需额外 spinlock。
 */
static int uart_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    size_t count = 0;

    (void)priv;

    if (!buf)
    {
        return -EINVAL;
    }

    if (flags & O_NONBLOCK)
    {
        /* 非阻塞路径：循环尝试接收，无数据时立即返回 */
        while (count < len)
        {
            ssize_t ret = mk_mq_recv_timeout_ns(&uart_rx_mq,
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
        ssize_t ret = mk_mq_recv(&uart_rx_mq, buf);
        if (ret < 0)
        {
            /* 可能被信号中断（-EINTR）或队列被销毁（-EIDRM） */
            return (int)ret;
        }
        count = 1;

        /* 批量读取后续已有数据（非阻塞） */
        while (count < len)
        {
            ret = mk_mq_recv_timeout_ns(&uart_rx_mq, buf + count, 0);
            if (ret <= 0)
            {
                break;
            }
            count++;
        }
    }

    return (int)count;
}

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
 */
static int uart_ioctl(void *priv, int cmd, void *arg)
{
    uart_priv_t *uart_priv = (uart_priv_t *)priv;
    USART_TypeDef *usart;
    mk_uart_config_t new_cfg;

    if (!uart_priv)
    {
        return -EINVAL;
    }

    usart = uart_priv->usart;
    if (!usart)
    {
        return -EINVAL;
    }

    switch (cmd)
    {
    /* ---- 波特率 ---- */
    case MK_UART_IOC_SET_BAUDRATE:
        if (!arg)
        {
            return -EINVAL;
        }
        new_cfg = uart_cur_config;
        new_cfg.baudrate = *(const uint32_t *)arg;
        uart_apply_config(usart, &new_cfg);
        return 0;

    case MK_UART_IOC_GET_BAUDRATE:
        if (!arg)
        {
            return -EINVAL;
        }
        *(uint32_t *)arg = uart_cur_config.baudrate;
        return 0;

    /* ---- 完整配置 ---- */
    case MK_UART_IOC_SET_CONFIG:
        if (!arg)
        {
            return -EINVAL;
        }
        uart_apply_config(usart, (const mk_uart_config_t *)arg);
        return 0;

    case MK_UART_IOC_GET_CONFIG:
        if (!arg)
        {
            return -EINVAL;
        }
        *(mk_uart_config_t *)arg = uart_cur_config;
        return 0;

    /* ---- 缓冲区信息 ---- */
    case MK_UART_IOC_GET_BUF_INFO:
    {
        mk_uart_buf_info_t *info;

        if (!arg)
        {
            return -EINVAL;
        }
        info = (mk_uart_buf_info_t *)arg;
        info->rx_count = (int)mk_mq_get_count(&uart_rx_mq);
        info->rx_size = UART_RX_MAX_MSGS;
        return 0;
    }

    case MK_UART_IOC_FLUSH_RX:
    {
        uint8_t dummy;
        /* 非阻塞排空消息队列 */
        while (mk_mq_recv_timeout_ns(&uart_rx_mq, &dummy, 0) > 0)
        {
        }
        return 0;
    }

    default:
        return -ENOSYS;
    }
}

/**
 * @brief UART 打开操作 - 记录打开标志
 */
static int uart_open(void *priv, int flags)
{
    uart_priv_t *uart_priv = (uart_priv_t *)priv;

    if (!uart_priv)
    {
        return -EINVAL;
    }

    uart_priv->flags = flags;
    return 0;
}

/**
 * @brief UART 关闭操作 - 清空接收缓冲
 */
static int uart_close(void *priv)
{
    uint8_t dummy;

    (void)priv;

    /* 非阻塞排空消息队列中残留的未读数据 */
    while (mk_mq_recv_timeout_ns(&uart_rx_mq, &dummy, 0) > 0)
    {
    }

    return 0;
}

/**
 * @brief UART poll 操作 — 查询设备就绪状态
 */
static int uart_poll(void *priv, int events)
{
    int revents = 0;

    (void)priv;

    if (events & POLLIN)
    {
        /* RX 消息队列中有数据即就绪 */
        if (mk_mq_get_count(&uart_rx_mq) > 0)
            revents |= POLLIN;
    }

    if (events & POLLOUT)
    {
        /* TX 始终就绪（阻塞写为忙等，非阻塞写立即返回） */
        revents |= POLLOUT;
    }

    return revents;
}

/**
 * @brief UART 操作接口
 */
static const mk_chardev_ops_t uart_ops = {
    .open  = uart_open,
    .close = uart_close,
    .write = uart_write,
    .read  = uart_read,
    .ioctl = uart_ioctl,
    .poll  = uart_poll,
};

/**
 * @brief UART 设备实例
 */
static mk_chardev_t uart0_dev = {
    .name = "uart0",
    .priv = &uart0_priv,
    .ops = &uart_ops,
};

/**
 * @brief UART 硬件初始化
 *
 * 配置 USART1: PA9(TX), PA10(RX), 115200-8-N-1
 * 注册中断处理函数实现接收
 */
static void uart_init(void)
{
    GPIO_InitTypeDef gpio_init;

    /* 初始化私有数据 */
    uart0_priv.usart = USART1;
    uart0_priv.flags = 0;

    /* 初始化接收消息队列（每消息 1 字节，最多 128 条，环形 FIFO，ISR 安全） */
    (void)mk_mq_init(&uart_rx_mq, uart_rx_mq_pool, UART_RX_POOL_SIZE,
                  UART_RX_MAX_MSGS, UART_RX_MSG_SIZE);

    /* 初始化默认配置 */
    uart_cur_config.baudrate = 115200;
    uart_cur_config.word_len = USART_WordLength_8b;
    uart_cur_config.stop_bits = USART_StopBits_1;
    uart_cur_config.parity = USART_Parity_No;
    uart_cur_config.flow_ctrl = USART_HardwareFlowControl_None;

    /* 使能 GPIOA 和 USART1 时钟 */
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);

    /* 配置 PA9 (USART1_TX) 为复用推挽输出 */
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource9, GPIO_AF_USART1);
    gpio_init.GPIO_Pin = GPIO_Pin_9;
    gpio_init.GPIO_Mode = GPIO_Mode_AF;
    gpio_init.GPIO_OType = GPIO_OType_PP;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(GPIOA, &gpio_init);

    /* 配置 PA10 (USART1_RX) 为复用输入 */
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource10, GPIO_AF_USART1);
    gpio_init.GPIO_Pin = GPIO_Pin_10;
    gpio_init.GPIO_Mode = GPIO_Mode_AF;
    gpio_init.GPIO_OType = GPIO_OType_PP;
    gpio_init.GPIO_Speed = GPIO_Speed_50MHz;
    gpio_init.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(GPIOA, &gpio_init);

    /* 应用硬件配置 */
    uart_apply_config(USART1, &uart_cur_config);

    /* 注册 IRQ 中断处理函数 */
    mk_irq_alloc(UART1_IRQ_INX, USART1, uart_irq_handler);

    /* 使能 USART1 接收中断 (RXNE) */
    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);

    /* 使能 NVIC 中的 USART1 中断 */
    mk_irq_enable(UART1_IRQ_INX);

    /* 注册字符设备 */
    mk_chardev_register(&uart0_dev);
}

MK_INIT_HIGH_HAD(uart_init);
