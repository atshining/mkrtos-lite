/*
 * uart_gd32.c — GD32F5xx USART 字符设备驱动 (中断 RX + 轮询 TX)
 *
 * 参照 netduino2/drv/uart.c 实现。
 * RX 始终中断驱动（消息队列），TX 默认为轮询忙等。
 * GPIO 引脚在 open() 时延迟配置，硬件初始化延迟到首次 open()。
 *
 * Compatible: gd,gd32-usart
 */

#define MK_HT_COMPAT  gd_gd32_usart
#include "htree/mk_hardtree_driver.h"

#include <gd32f527.h>
#include <types.h>
#include <chardev.h>
#include <message_queue.h>
#include <gpio_core.h>
#include <irq.h>
#include <auto_call.h>
#include <err.h>
#include <printk.h>
#include <fcntl.h>
#include <poll.h>
#include <uart.h>

#if IS_ENABLED(CONFIG_DRV_UART_GD32)

/* ---- 引脚数量 (TX + RX) ---- */
#define GD32_UART_PIN_COUNT  2

/* ---- 引脚描述 ---- */
typedef struct {
    uint8_t chip_id;
    uint8_t pin;
    uint8_t af;
} uart_pin_desc_t;

/* ---- 每实例引脚表 (从设备树 pinctrl-0 编译期展开) ---- */
#define MK_UART_PINS_DECLARE(_id) \
    static const uart_pin_desc_t MK_CAT(uart_pins_, _id)[] = { \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 0), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 1), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 2) }, \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 3), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 4), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 5) }, \
    }
MK_HT_DRIVER_FOREACH(MK_UART_PINS_DECLARE);

/* ---- UART 设备结构体 ---- */
typedef struct uart_dev {
    mk_chardev_t  dev;
    uint32_t      periph;          /* GD32 USART 基址 */
    int           irq_inx;         /* NVIC 中断号 */
    uint8_t       opened;
    uint8_t       irq_allocated;
    int           inst_id;          /* 设备树实例索引 (0..N-1) */
    const uart_pin_desc_t *pins;   /* 引脚表 */
    mk_message_queue_t rx_mq;
} uart_dev_t;

/* ---- 每实例静态数据 ---- */
#define MK_UART_INST_DECLARE(_id) \
    static uart_dev_t MK_CAT(uart_, _id) = { \
        .periph  = (uint32_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0), \
        .irq_inx = (int)MK_HT_DRIVER_PROP_ELEM(_id, irq, 0, 0), \
        .inst_id = _id, \
        .pins    = MK_CAT(uart_pins_, _id), \
    }; \
    static uint8_t MK_CAT(uart_rx_pool_, _id)[256]
MK_HT_DRIVER_FOREACH(MK_UART_INST_DECLARE);

/* ---- RCU 时钟查表 ---- */
static uint32_t uart_get_rcu(uint32_t p)
{
    if (p == USART0) return RCU_USART0;
    if (p == USART1) return RCU_USART1;
    if (p == USART2) return RCU_USART2;
    return 0;
}

/* ================================================================
 * GPIO 引脚配置（通过 gpio_core 子系统）
 * ================================================================ */

static int uart_gpio_configure_pins(const uart_pin_desc_t *pins, int count)
{
    int i;

    for (i = 0; i < count; i++)
    {
        mk_gpio_chip_t *chip;
        mk_gpio_pin_config_t cfg;

        chip = mk_gpio_chip_find(pins[i].chip_id);
        if (!chip || !chip->ops || !chip->ops->configure_pin)
        {
            mk_gpio_chip_put(chip);
            return -ENODEV;
        }

        cfg.pin   = pins[i].pin;
        cfg.mode  = 0x02; /* GPIO_Mode_AF */
        cfg.otype = 0x00; /* GPIO_OType_PP */
        cfg.speed = 0x02; /* GPIO_Speed_50MHz */
        cfg.pupd  = 0x01; /* GPIO_PuPd_UP */
        cfg.af    = pins[i].af;

        chip->ops->configure_pin(chip, &cfg);
        mk_gpio_chip_put(chip);
    }
    return 0;
}

/* ================================================================
 * ISR (中断 RX + 错误处理)
 * ================================================================ */

static void uart_irq_handler(mk_irq_entry_t *irq)
{
    uart_dev_t *ud = (uart_dev_t *)irq->priv;

    if (RESET != usart_flag_get(ud->periph, USART_FLAG_RBNE))
    {
        uint8_t ch = (uint8_t)(USART_DATA(ud->periph) & 0xFFU);
        mk_mq_send_from_isr(&ud->rx_mq, &ch);
        if (mk_chardev_poll_notify(&ud->dev))
            mk_thread_schedule_defer();
    }

    /* 错误标志：读 DR 清除 FE/PE/NE/ORE */
    if (usart_flag_get(ud->periph,
            USART_FLAG_ORERR | USART_FLAG_FERR |
            USART_FLAG_PERR | USART_FLAG_NERR) != RESET)
    {
        (void)(USART_DATA(ud->periph) & 0xFFU);
    }
}

/* ================================================================
 * 硬件初始化
 * ================================================================ */

static int uart_hw_init(uart_dev_t *ud)
{
    uint32_t rcu = uart_get_rcu(ud->periph);
    int ret;

    if (!rcu) return -ENODEV;

    ret = uart_gpio_configure_pins(ud->pins, GD32_UART_PIN_COUNT);
    if (ret < 0) return ret;

    rcu_periph_clock_enable(rcu);

    usart_deinit(ud->periph);
    usart_baudrate_set(ud->periph, 115200U);
    usart_parity_config(ud->periph, USART_PM_NONE);
    usart_word_length_set(ud->periph, USART_WL_8BIT);
    usart_stop_bit_set(ud->periph, USART_STB_1BIT);
    usart_transmit_config(ud->periph, USART_TRANSMIT_ENABLE);
    usart_receive_config(ud->periph, USART_RECEIVE_ENABLE);

    if (!mk_irq_alloc(ud->irq_inx, ud, uart_irq_handler))
    {
        rcu_periph_clock_disable(rcu);
        return -EBUSY;
    }
    ud->irq_allocated = 1;

    usart_interrupt_enable(ud->periph, USART_INT_RBNE);
    mk_irq_enable(ud->irq_inx);
    usart_enable(ud->periph);

    return 0;
}

static void uart_hw_deinit(uart_dev_t *ud)
{
    if (!ud->opened) return;

    usart_interrupt_disable(ud->periph, USART_INT_RBNE);
    usart_disable(ud->periph);

    if (ud->irq_allocated)
    {
        mk_irq_disable(ud->irq_inx);
        mk_irq_free(ud->irq_inx);
        ud->irq_allocated = 0;
    }

    uint32_t rcu = uart_get_rcu(ud->periph);
    if (rcu) rcu_periph_clock_disable(rcu);
}

/* ================================================================
 * chardev ops
 * ================================================================ */

static int uart_open(void *priv, int flags)
{
    uart_dev_t *ud = (uart_dev_t *)priv;
    int ret = 0;

    if (!ud->opened) {
        ret = uart_hw_init(ud);
        if (ret == 0) ud->opened = 1;
    }
    return ret;
}

static int uart_close(void *priv)
{
    uart_dev_t *ud = (uart_dev_t *)priv;
    uint8_t dummy;

    usart_interrupt_disable(ud->periph, USART_INT_RBNE);
    while (mk_mq_recv_timeout_ns(&ud->rx_mq, &dummy, 0) > 0)
        ;
    uart_hw_deinit(ud);
    ud->opened = 0;
    return 0;
}

static int uart_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    uart_dev_t *ud = (uart_dev_t *)priv;

    if (flags & O_NONBLOCK)
    {
        if (RESET == usart_flag_get(ud->periph, USART_FLAG_TBE))
            return -EAGAIN;
        USART_DATA(ud->periph) = (uint32_t)buf[0];
        return 1;
    }

    for (size_t i = 0; i < len; i++)
    {
        while (RESET == usart_flag_get(ud->periph, USART_FLAG_TBE)) { }
        USART_DATA(ud->periph) = (uint32_t)buf[i];
    }
    while (RESET == usart_flag_get(ud->periph, USART_FLAG_TC)) { }
    return (int)len;
}

static int uart_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    uart_dev_t *ud = (uart_dev_t *)priv;
    size_t count = 0;

    if (flags & O_NONBLOCK)
    {
        while (count < len)
        {
            if (mk_mq_recv_timeout_ns(&ud->rx_mq, buf + count, 0) <= 0)
                break;
            count++;
        }
        return (int)count;
    }

    ssize_t ret = mk_mq_recv(&ud->rx_mq, buf);
    if (ret < 0) return (int)ret;
    count = 1;

    while (count < len)
    {
        if (mk_mq_recv_timeout_ns(&ud->rx_mq, buf + count, 0) <= 0)
            break;
        count++;
    }
    return (int)count;
}

static int uart_ioctl(void *priv, int cmd, void *arg)
{
    uart_dev_t *ud = (uart_dev_t *)priv;
    switch (cmd)
    {
    case MK_UART_IOC_SET_BAUDRATE:
        if (arg) usart_baudrate_set(ud->periph, *(uint32_t *)arg);
        return 0;
    default:
        return -ENOTSUP;
    }
}

static int uart_poll(void *priv, int events)
{
    uart_dev_t *ud = (uart_dev_t *)priv;
    int revents = 0;
    if ((events & POLLIN) && mk_mq_get_count(&ud->rx_mq) > 0)
        revents |= POLLIN;
    return revents;
}

static const mk_chardev_ops_t uart_ops = {
    .open = uart_open, .close = uart_close,
    .write = uart_write, .read = uart_read,
    .ioctl = uart_ioctl, .poll = uart_poll,
};

/* ================================================================
 * 驱动初始化 (MK_INIT_HIGH_HAD, 优先级 103)
 * ================================================================ */

static void uart_gd32_init(void)
{
#define MK_UART_REG_ONE(_id) do { \
    uart_dev_t *ud = &MK_CAT(uart_, _id); \
    mk_mq_init(&ud->rx_mq, MK_CAT(uart_rx_pool_, _id), 256, 256, 1); \
    ud->dev.name = "uart"; \
    ud->dev.priv = ud; \
    ud->dev.ops  = &uart_ops; \
    mk_chardev_register(&ud->dev); \
} while(0)
    MK_HT_DRIVER_FOREACH(MK_UART_REG_ONE);
}
MK_INIT_HIGH_HAD(uart_gd32_init);

#endif /* CONFIG_DRV_UART_GD32 */
