/**
 * @file i2c_stm32.c
 * @author ATShining (1358745329@qq.com)
 * @brief STM32F2xx I2C 总线驱动 — 轮询 + 中断模式
 * @version 0.1
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 */
#include <i2c_core.h>
#include <gpio_core.h>
#include <irq.h>
#include <auto_call.h>
#include <util.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>

/* HardTree */
#define MK_HT_COMPAT  st_stm32_i2c
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#include "htree/mk_ht_pinctrl.h"
#include <stm32f2xx_i2c.h>
#include <stm32f2xx_rcc.h>

/* ================================================================
 * I2C 中断向量索引（对应 NVIC IRQn 值）
 * ================================================================ */

#define I2C1_EV_IRQ_INX  31
#define I2C1_ER_IRQ_INX  32
#define I2C2_EV_IRQ_INX  33
#define I2C2_ER_IRQ_INX  34
#define I2C3_EV_IRQ_INX  72
#define I2C3_ER_IRQ_INX  73

/* ================================================================
 * 默认 I2C 配置
 * ================================================================ */

/*
 * I2C 默认配置 — 时钟频率从设备树获取。
 * 设备树: clock-frequency = <100000>; (100kHz=标准, 400000=快速)
 */
#define MK_I2C_PER_INST_CONFIG(_id) \
    (mk_i2c_config_t){ \
        .speed      = (MK_HT_DRIVER_PROP_ELEM_OR(_id, clock_frequency, 0, 0, 100000) <= 100000 \
                        ? I2C_SPEED_STANDARD : I2C_SPEED_FAST), \
        .addressing = I2C_ADDRESSING_7BIT, \
    }

/* ================================================================
 * I2C 引脚描述
 * ================================================================ */

typedef struct i2c_pin_desc
{
    uint8_t chip_id;  //!< GPIO 芯片编号 (0=GPIOA, 1=GPIOB, 2=GPIOC...)
    uint8_t pin;      //!< 引脚编号 (0-15)
    uint8_t af;       //!< 复用功能编号 (4=AF4，即 I2C)
} i2c_pin_desc_t;

/* 引脚表从设备树 pinctrl-0 自动生成
 * pinctrl-0: <chip_id pin af chip_id pin af> — 每组 3 元
 * SCL: [0]=chip_id, [1]=pin, [2]=af; SDA: [3]=chip_id, [4]=pin, [5]=af */
#define MK_I2C_PINS_DECLARE(_id) \
    static const i2c_pin_desc_t MK_CAT(i2c_pins_, _id)[] = { \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 0), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 1),  /* SCL pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 2) },/* SCL af */  \
        { (uint8_t)MK_HT_NODE_PROP_ELEM( \
              MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 3), port_source, 0, 0), \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 4),  /* SDA pin */ \
          (uint8_t)MK_HT_DRIVER_PROP_ELEM(_id, pinctrl_0, 0, 5) },/* SDA af */  \
    }
MK_HT_DRIVER_FOREACH(MK_I2C_PINS_DECLARE);

/* ================================================================
 * GPIO 引脚配置（通过 gpio_core 子系统）
 * ================================================================ */

/**
 * @brief 通过 GPIO 子系统配置 I2C 引脚为开漏输出 + AF
 *
 * 与 SPI 驱动的 spi_gpio_configure_pins 模式一致。
 * 延迟到 chardev open 时调用，避免与 GPIO 子系统的初始化顺序依赖。
 */
static int i2c_gpio_configure_pins(const i2c_pin_desc_t *pins, int pin_count)
{
    int i;

    for (i = 0; i < pin_count; i++)
    {
        mk_gpio_chip_t *chip;
        mk_gpio_pin_config_t cfg;

        chip = mk_gpio_chip_find(pins[i].chip_id);
        if (!chip || !chip->ops || !chip->ops->configure_pin)
        {
            mk_gpio_chip_put(chip);
            return -ENODEV;
        }

        cfg.mode  = 0x02;   /* GPIO_Mode_AF — 复用功能 */
        cfg.otype = 0x01;   /* GPIO_OType_OD — 开漏输出（I2C 要求） */
        cfg.speed = 0x02;   /* GPIO_Speed_50MHz */
        cfg.pupd  = 0x00;   /* GPIO_PuPd_NOPULL — 外部上拉 */
        cfg.af    = pins[i].af;

        chip->ops->configure_pin(chip, &cfg);
        mk_gpio_chip_put(chip);
    }

    return 0;
}

/* ================================================================
 * 驱动级状态
 * ================================================================ */

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
/**
 * @brief 跟踪每个总线的 EV/ER IRQ 分配状态
 *
 * 索引 = bus_id，值与 I2C1/I2C2/I2C3 分别对应。
 */
static bool_t i2c_ev_irq_allocated[3] = {FALSE, FALSE, FALSE};
static bool_t i2c_er_irq_allocated[3] = {FALSE, FALSE, FALSE};
#endif

/** 获取 bus_id 对应的 I2C 事件中断索引 */
static int get_i2c_ev_irq_inx(int bus_id)
{
    switch (bus_id)
    {
    case 0: return I2C1_EV_IRQ_INX;
    case 1: return I2C2_EV_IRQ_INX;
    case 2: return I2C3_EV_IRQ_INX;
    default: return -1;
    }
}

/** 获取 bus_id 对应的 I2C 错误中断索引 */
static int get_i2c_er_irq_inx(int bus_id)
{
    switch (bus_id)
    {
    case 0: return I2C1_ER_IRQ_INX;
    case 1: return I2C2_ER_IRQ_INX;
    case 2: return I2C3_ER_IRQ_INX;
    default: return -1;
    }
}

/* ================================================================
 * 硬件配置辅助
 * ================================================================ */

/** I2C APB1 时钟频率 (MHz) — STM32F205 通常在 30MHz */
#define I2C_APB1_CLK_MHZ  30

/**
 * @brief 将总线速率 (Hz) 转换为 I2C_InitTypeDef 并应用到硬件
 *
 * 根据速率选择标准模式或快速模式，计算 CCR/TRISE 值。
 */
static void stm32_i2c_apply_config(I2C_TypeDef *i2c, const mk_i2c_config_t *cfg)
{
    I2C_InitTypeDef init;

    I2C_StructInit(&init);

    init.I2C_Mode = I2C_Mode_I2C;
    init.I2C_Ack  = I2C_Ack_Enable;
    init.I2C_AcknowledgedAddress = (cfg->addressing == I2C_ADDRESSING_10BIT)
                                   ? I2C_AcknowledgedAddress_10bit
                                   : I2C_AcknowledgedAddress_7bit;
    init.I2C_OwnAddress1 = 0x00; /* 主模式无需本机地址 */

    if (cfg->speed <= I2C_SPEED_STANDARD)
    {
        /* 标准模式: 100 kHz */
        init.I2C_ClockSpeed = I2C_SPEED_STANDARD;
        init.I2C_DutyCycle  = I2C_DutyCycle_2;
    }
    else
    {
        /* 快速模式: 400 kHz */
        init.I2C_ClockSpeed = I2C_SPEED_FAST;
        init.I2C_DutyCycle  = I2C_DutyCycle_16_9;
    }

    /* 软件复位后重新初始化 */
    I2C_Cmd(i2c, DISABLE);
    I2C_SoftwareResetCmd(i2c, ENABLE);
    I2C_SoftwareResetCmd(i2c, DISABLE);

    /* 设置时钟频率 */
    I2C_Init(i2c, &init);

    I2C_Cmd(i2c, ENABLE);
}

/* ================================================================
 * I2C 轮询模式主传输
 * ================================================================ */

/**
 * @brief 向 I2C 总线发送一个字节
 */
static inline void i2c_send_byte(I2C_TypeDef *i2c, uint8_t data)
{
    I2C_SendData(i2c, data);
}

/**
 * @brief 执行轮询模式主传输
 *
 * 遍历消息数组 msgs[0..num-1]：
 * - 写消息: START → ADDR(W) → DATA... → [STOP|REPEATED START]
 * - 读消息: START → ADDR(R) → DATA... → [STOP|REPEATED START]
 * - NOSTOP 标志控制消息间发送 REPEATED START 而非 STOP
 *
 * 仅支持 7 位地址主模式。10 位地址硬件逻辑在 STM32 BSP 层处理。
 */
static int stm32_i2c_master_xfer_poll(mk_i2c_bus_t *bus, mk_i2c_msg_t *msgs, int num)
{
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;
    int total = 0;
    int i;
    int retry;

    if (!i2c)
    {
        return -EINVAL;
    }

    /* 等待总线空闲（带超时，避免死等） */
    retry = 0;
    while (I2C_GetFlagStatus(i2c, I2C_FLAG_BUSY))
    {
        if (++retry > 1000000) return -EIO;
    }

    for (i = 0; i < num; i++)
    {
        mk_i2c_msg_t *m = &msgs[i];
        int is_read = (m->flags & I2C_M_RD) ? 1 : 0;
        uint16_t j;

        /* —— 发送 START 条件 —— */
        I2C_GenerateSTART(i2c, ENABLE);
        retry = 0;
        while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_MODE_SELECT))
        {
            if (++retry > 1000000) return -EIO;
        }

        /* —— 发送从机地址 —— */
        if (m->flags & I2C_M_TEN)
        {
            /* 10 位地址: 首字节 11110XX + W, 接着是地址低 8 位 */
            uint8_t header = (uint8_t)(0xF0 | ((m->addr >> 8) & 0x06));
            I2C_Send7bitAddress(i2c, header, I2C_Direction_Transmitter);
            retry = 0;
            while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED))
            {
                if (++retry > 1000000) return -EIO;
            }
            /* 发送地址低字节 */
            I2C_SendData(i2c, (uint8_t)(m->addr & 0xFF));
            retry = 0;
            while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_BYTE_TRANSMITTED))
            {
                if (++retry > 1000000) return -EIO;
            }
            if (is_read)
            {
                /* REPEATED START 切换到读 */
                I2C_GenerateSTART(i2c, ENABLE);
                retry = 0;
                while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_MODE_SELECT))
                {
                    if (++retry > 1000000) return -EIO;
                }
                I2C_Send7bitAddress(i2c, header | 0x01, I2C_Direction_Receiver);
            }
        }
        else
        {
            /* 7 位地址 */
            I2C_Send7bitAddress(i2c, (uint8_t)(m->addr << 1),
                                is_read ? I2C_Direction_Receiver
                                        : I2C_Direction_Transmitter);
        }

        if (is_read)
        {
            /* 等待 EV6: 接收器模式选中 */
            retry = 0;
            while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_RECEIVER_MODE_SELECTED))
            {
                if (++retry > 1000000) return -EIO;
            }

            /* 接收数据 */
            for (j = 0; j < m->len; j++)
            {
                /* 倒数第二个字节设置 NACK */
                if (j == m->len - 2)
                {
                    I2C_AcknowledgeConfig(i2c, DISABLE);
                }
                /* 最后一个字节也保持 NACK，并在完成后发 STOP */
                if (j == m->len - 1)
                {
                    /* 最后一个字节：若还有后续消息且 NOSTOP 则发 REPEATED START，
                     * 否则发 STOP */
                    int is_last_msg = ((i == num - 1) ||
                                       !(m->flags & I2C_M_NOSTOP));
                    if (is_last_msg)
                    {
                        /* 在读取最后一个字节前设置 STOP */
                        I2C_GenerateSTOP(i2c, ENABLE);
                    }
                }

                /* 等待 RXNE */
                retry = 0;
                while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_BYTE_RECEIVED))
                {
                    if (++retry > 1000000) return -EIO;
                }

                m->buf[j] = I2C_ReceiveData(i2c);
            }

            /* 恢复 ACK 以便下次使用 */
            I2C_AcknowledgeConfig(i2c, ENABLE);
        }
        else
        {
            /* 写操作：等待 EV6 (发送器模式选中) */
            retry = 0;
            while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_TRANSMITTER_MODE_SELECTED))
            {
                if (++retry > 1000000) return -EIO;
            }

            /* 发送数据字节 */
            for (j = 0; j < m->len; j++)
            {
                I2C_SendData(i2c, m->buf[j]);

                /* 等待 EV8: 字节发送完成 */
                retry = 0;
                while (!I2C_CheckEvent(i2c, I2C_EVENT_MASTER_BYTE_TRANSMITTED))
                {
                    if (++retry > 1000000) return -EIO;
                }
            }

            /* 非最后一条消息且设置了 NOSTOP → REPEATED START
             * 最后一条消息或未设 NOSTOP → STOP */
            if ((i == num - 1) || !(m->flags & I2C_M_NOSTOP))
            {
                I2C_GenerateSTOP(i2c, ENABLE);
            }
        }

        total += m->len;
    }

    return total;
}

/* ================================================================
 * 中断模式 ISR 处理
 * ================================================================ */

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)

/**
 * @brief I2C 事件中断处理函数（EV IRQ）
 *
 * 处理 SB、ADDR、TXE、RXNE、BTF 等主模式事件。
 * 核心层的 i2c_core_isr_* 辅助函数管理消息状态机。
 */
static void stm32_i2c_ev_irq_handler(mk_irq_entry_t *irq)
{
    mk_i2c_bus_t *bus = (mk_i2c_bus_t *)irq->priv;
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c)
    {
        return;
    }

    /* SB: 起始条件已发送 */
    if (I2C_GetITStatus(i2c, I2C_IT_SB) != RESET)
    {
        /* 10 位读取重启动：直接发送读标头 11110XX|R */
        if (bus->cur_10bit_read_restart)
        {
            mk_i2c_msg_t *msg = &bus->cur_msgs[bus->cur_msg_idx];
            uint8_t read_header = (uint8_t)(0xF1 | ((msg->addr >> 8) & 0x06));
            bus->cur_10bit_read_restart = FALSE;
            I2C_Send7bitAddress(i2c, read_header, I2C_Direction_Receiver);
            return;
        }

        /* 发送从机地址的首字节 */
        uint8_t addr_byte = mk_i2c_core_isr_get_tx_byte(bus);

        /*
         * addr_byte 的含义：
         * - 7 位地址：已含 R/W 方向位，可直接调用 I2C_Send7bitAddress
         * - 10 位地址首字节：11110XX+W，标头不含数据方向位。
         *   硬件根据标头判断 10bit 模式，之后触发 ADD10 中断而非 ADDR。
         */
        I2C_Send7bitAddress(i2c, addr_byte, I2C_Direction_Transmitter);
        return;
    }

    /* ADD10: 10 位地址的首字节已发送，需发送地址低字节 */
    if (I2C_GetITStatus(i2c, I2C_IT_ADD10) != RESET)
    {
        /* 发送地址低字节（addr[7:0]） */
        uint8_t addr_low = mk_i2c_core_isr_get_tx_byte(bus);
        I2C_SendData(i2c, addr_low);

        /*
         * 地址两个字节均已发出。之后硬件将触发 ADDR 事件，
         * 此时 i2c_core_isr_is_read() 的返回值决定后续方向：
         *   - 写 → 直接进入数据阶段
         *   - 读 → 由 ADDR 处理中的逻辑发送 REPEATED START+读标头
         */
        return;
    }

    /* ADDR: 地址已发送 */
    if (I2C_GetITStatus(i2c, I2C_IT_ADDR) != RESET)
    {
        mk_i2c_msg_t *msg = &bus->cur_msgs[bus->cur_msg_idx];

        /* 读 SR2 清除 ADDR 标志 */
        (void)i2c->SR2;

        /*
         * 10 位读取：地址两字节已发送完毕（写标头+低地址），
         * 但方向位为读，需要发送 REPEATED START+读标头 切换方向。
         */
        if ((msg->flags & I2C_M_TEN) && i2c_core_isr_is_read(bus))
        {
            /* 设置标志 → 下次 SB 中断直接发送读标头 */
            bus->cur_10bit_read_restart = TRUE;
            I2C_GenerateSTART(i2c, ENABLE);
            return;
        }

        if (i2c_core_isr_is_read(bus))
        {
            /* 单字节读取：提前关闭 ACK */
            if (i2c_core_isr_is_last_byte(bus))
            {
                I2C_AcknowledgeConfig(i2c, DISABLE);
            }
        }
        else
        {
            /* 发送第一个数据字节 */
            uint8_t data = mk_i2c_core_isr_get_tx_byte(bus);
            I2C_SendData(i2c, data);
        }
        return;
    }

    /* TXE: 发送缓冲区空 */
    if (I2C_GetITStatus(i2c, I2C_IT_TXE) != RESET)
    {
        if (!i2c_core_isr_is_read(bus))
        {
            /* 发送下一个字节 */
            if (i2c_core_isr_is_last_byte(bus))
            {
                /* 所有数据已发送，发 STOP */
                if (!(bus->cur_msgs[bus->cur_msg_idx].flags & I2C_M_NOSTOP) ||
                    bus->cur_msg_idx >= bus->cur_num - 1)
                {
                    I2C_GenerateSTOP(i2c, ENABLE);
                }
            }

            /* 检查是否推进消息 */
            if (i2c_core_isr_is_last_byte(bus))
            {
                i2c_core_isr_advance_msg(bus);

                if (i2c_core_isr_is_msg_done(bus))
                {
                    I2C_ITConfig(i2c, I2C_IT_EVT, DISABLE);
                    I2C_ITConfig(i2c, I2C_IT_BUF, DISABLE);
                    i2c_core_isr_transfer_done(bus);
                    return;
                }

                /* REPEATED START */
                I2C_GenerateSTART(i2c, ENABLE);
                return;
            }

            {
                uint8_t data = mk_i2c_core_isr_get_tx_byte(bus);
                I2C_SendData(i2c, data);
            }
        }
        return;
    }

    /* RXNE: 接收数据就绪 */
    if (I2C_GetITStatus(i2c, I2C_IT_RXNE) != RESET)
    {
        if (i2c_core_isr_is_read(bus))
        {
            uint8_t data = I2C_ReceiveData(i2c);
            i2c_core_isr_put_rx_byte(bus, data);

            /* 倒数第二个字节：关闭 ACK */
            if (bus->cur_pos >= bus->cur_msgs[bus->cur_msg_idx].len - 1)
            {
                I2C_AcknowledgeConfig(i2c, DISABLE);
            }

            /* 最后一个字节后推进 */
            if (i2c_core_isr_is_last_byte(bus))
            {
                i2c_core_isr_advance_msg(bus);

                if (i2c_core_isr_is_msg_done(bus))
                {
                    I2C_ITConfig(i2c, I2C_IT_EVT, DISABLE);
                    I2C_ITConfig(i2c, I2C_IT_BUF, DISABLE);
                    i2c_core_isr_transfer_done(bus);
                    return;
                }

                /* 恢复 ACK 并发送 REPEATED START */
                I2C_AcknowledgeConfig(i2c, ENABLE);
                I2C_GenerateSTART(i2c, ENABLE);
                return;
            }
        }
        return;
    }

    /* BTF: 字节传输完成（当 TXE 已清除但字节仍在移位时触发） */
    if (I2C_GetITStatus(i2c, I2C_IT_BTF) != RESET)
    {
        if (!i2c_core_isr_is_read(bus))
        {
            if (i2c_core_isr_is_last_byte(bus))
            {
                /* STOP 已在 TXE 处理中发送 */
            }
        }
        return;
    }
}

/**
 * @brief I2C 错误中断处理函数（ER IRQ）
 *
 * 处理 BERR（总线错误）、AF（应答失败）、ARLO（仲裁丢失）等。
 * 出错后通知核心层传输出错，唤醒等待线程。
 */
static void stm32_i2c_er_irq_handler(mk_irq_entry_t *irq)
{
    mk_i2c_bus_t *bus = (mk_i2c_bus_t *)irq->priv;
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c)
    {
        return;
    }

    /* BERR: 总线错误 */
    if (I2C_GetITStatus(i2c, I2C_IT_BERR) != RESET)
    {
        I2C_ClearITPendingBit(i2c, I2C_IT_BERR);
    }

    /* AF: 应答失败（NACK） */
    if (I2C_GetITStatus(i2c, I2C_IT_AF) != RESET)
    {
        I2C_ClearITPendingBit(i2c, I2C_IT_AF);
    }

    /* ARLO: 仲裁丢失 */
    if (I2C_GetITStatus(i2c, I2C_IT_ARLO) != RESET)
    {
        I2C_ClearITPendingBit(i2c, I2C_IT_ARLO);
    }

    /* OVR: 溢出/欠载 */
    if (I2C_GetITStatus(i2c, I2C_IT_OVR) != RESET)
    {
        I2C_ClearITPendingBit(i2c, I2C_IT_OVR);
    }

    /* 发送 STOP 终止当前传输 */
    I2C_GenerateSTOP(i2c, ENABLE);

    /* 关闭所有中断 */
    I2C_ITConfig(i2c, I2C_IT_EVT, DISABLE);
    I2C_ITConfig(i2c, I2C_IT_BUF, DISABLE);
    I2C_ITConfig(i2c, I2C_IT_ERR, DISABLE);

    /* 通知核心层传输出错，唤醒等待线程 */
    i2c_core_isr_transfer_error(bus);
}

#endif /* CONFIG_I2C_INTERRUPT */

/* ================================================================
 * chardev ops 实现 —— 驱动硬件操作
 * ================================================================ */

/**
 * @brief 硬件初始化（chardev open 回调）
 *
 * 分三步：
 * 1. 通过 GPIO 子系统配置 I2C 引脚
 * 2. 使能 I2C 外设时钟
 * 3. 应用当前保存的 I2C 配置
 *
 * GPIO 配置延迟到 open 时完成，以解耦与 GPIO 子系统的初始化顺序。
 */
static int stm32_i2c_init(mk_i2c_bus_t *bus)
{
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c)
    {
        return -EINVAL;
    }

    /* 1. 通过 GPIO 子系统配置引脚 */
    {
        const i2c_pin_desc_t *pins = NULL;
        int pin_count = 0;
        int ret;

        switch (bus->bus_id)
        {
#if MK_HT_DRIVER_NUM() > 0
        case 0:
            pins = MK_CAT(i2c_pins_, 0);
            pin_count = (int)ARRARY_LEN(MK_CAT(i2c_pins_, 0));
            break;
#endif
#if MK_HT_DRIVER_NUM() > 1
        case 1:
            pins = MK_CAT(i2c_pins_, 1);
            pin_count = (int)ARRARY_LEN(MK_CAT(i2c_pins_, 1));
            break;
#endif
#if MK_HT_DRIVER_NUM() > 2
        case 2:
            pins = MK_CAT(i2c_pins_, 2);
            pin_count = (int)ARRARY_LEN(MK_CAT(i2c_pins_, 2));
            break;
#endif
        default:
            return -EINVAL;
        }

        if (pins)
        {
            ret = i2c_gpio_configure_pins(pins, pin_count);
            if (ret < 0)
            {
                return ret;
            }
        }
    }

    /* 2. 使能 I2C 外设时钟（所有 I2C 均在 APB1 总线上） */
    switch (bus->bus_id)
    {
    case 0:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C1, ENABLE);
        break;
    case 1:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C2, ENABLE);
        break;
    case 2:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C3, ENABLE);
        break;
    default:
        return -EINVAL;
    }

    /* 3. 应用当前配置 */
    stm32_i2c_apply_config(i2c, &bus->config);

    /* 4. 恢复中断模式（若上次打开时已启用） */
#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    if (bus->irq_mode)
    {
        int ev_inx = get_i2c_ev_irq_inx(bus->bus_id);
        int er_inx = get_i2c_er_irq_inx(bus->bus_id);

        if (ev_inx >= 0 && !i2c_ev_irq_allocated[bus->bus_id])
        {
            mk_irq_alloc(ev_inx, bus, stm32_i2c_ev_irq_handler);
            mk_irq_enable(ev_inx);
            i2c_ev_irq_allocated[bus->bus_id] = TRUE;
        }

        if (er_inx >= 0 && !i2c_er_irq_allocated[bus->bus_id])
        {
            mk_irq_alloc(er_inx, bus, stm32_i2c_er_irq_handler);
            mk_irq_enable(er_inx);
            i2c_er_irq_allocated[bus->bus_id] = TRUE;
        }

        /* 使能 I2C 外设级中断 */
        I2C_ITConfig(i2c, I2C_IT_EVT, ENABLE);
        I2C_ITConfig(i2c, I2C_IT_BUF, ENABLE);
        I2C_ITConfig(i2c, I2C_IT_ERR, ENABLE);
    }
#endif

    return 0;
}

/**
 * @brief 硬件去初始化（chardev close 回调）
 */
static void stm32_i2c_deinit(mk_i2c_bus_t *bus)
{
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c)
    {
        return;
    }

    I2C_Cmd(i2c, DISABLE);

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    /* 释放 EV/ER IRQ */
    if (i2c_ev_irq_allocated[bus->bus_id])
    {
        int ev_inx = get_i2c_ev_irq_inx(bus->bus_id);

        if (ev_inx >= 0)
        {
            I2C_ITConfig(i2c, I2C_IT_EVT, DISABLE);
            I2C_ITConfig(i2c, I2C_IT_BUF, DISABLE);
            mk_irq_disable(ev_inx);
            mk_irq_free(ev_inx);
            i2c_ev_irq_allocated[bus->bus_id] = FALSE;
        }
    }

    if (i2c_er_irq_allocated[bus->bus_id])
    {
        int er_inx = get_i2c_er_irq_inx(bus->bus_id);

        if (er_inx >= 0)
        {
            I2C_ITConfig(i2c, I2C_IT_ERR, DISABLE);
            mk_irq_disable(er_inx);
            mk_irq_free(er_inx);
            i2c_er_irq_allocated[bus->bus_id] = FALSE;
        }
    }
#endif

    /* 关闭 I2C 外设时钟 */
    switch (bus->bus_id)
    {
    case 0:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C1, DISABLE);
        break;
    case 1:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C2, DISABLE);
        break;
    case 2:
        RCC_APB1PeriphClockCmd(RCC_APB1Periph_I2C3, DISABLE);
        break;
    default:
        break;
    }
}

/**
 * @brief 应用 I2C 配置到硬件
 */
static int stm32_i2c_configure(mk_i2c_bus_t *bus, const mk_i2c_config_t *cfg)
{
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c || !cfg)
    {
        return -EINVAL;
    }

    stm32_i2c_apply_config(i2c, cfg);
    return 0;
}

#if IS_ENABLED(CONFIG_I2C_INTERRUPT)

/**
 * @brief 启动中断模式传输
 *
 * 核心层已设置 cur_msgs/cur_num。驱动仅需使能 I2C 中断
 * 并发送 START 条件，后续由 ISR 接管消息状态机。
 */
static int stm32_i2c_master_xfer_start(mk_i2c_bus_t *bus)
{
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c)
    {
        return -EINVAL;
    }

    /* 使能事件和错误中断 */
    I2C_ITConfig(i2c, I2C_IT_EVT, ENABLE);
    I2C_ITConfig(i2c, I2C_IT_BUF, ENABLE);
    I2C_ITConfig(i2c, I2C_IT_ERR, ENABLE);

    /* 发送 START 条件，后续由 ISR (SB 事件) 接管 */
    I2C_GenerateSTART(i2c, ENABLE);

    return 0;
}

/**
 * @brief 切换中断/轮询模式
 */
static int stm32_i2c_set_mode(mk_i2c_bus_t *bus, int irq_mode)
{
    I2C_TypeDef *i2c = (I2C_TypeDef *)bus->hw_base;

    if (!i2c)
    {
        return -EINVAL;
    }

    if (irq_mode)
    {
        /* 启用中断模式：分配 EV/ER IRQ */
        int ev_inx = get_i2c_ev_irq_inx(bus->bus_id);
        int er_inx = get_i2c_er_irq_inx(bus->bus_id);

        if (ev_inx < 0 || er_inx < 0) return -EINVAL;

        if (!i2c_ev_irq_allocated[bus->bus_id])
        {
            mk_irq_alloc(ev_inx, bus, stm32_i2c_ev_irq_handler);
            mk_irq_enable(ev_inx);
            i2c_ev_irq_allocated[bus->bus_id] = TRUE;
        }

        if (!i2c_er_irq_allocated[bus->bus_id])
        {
            mk_irq_alloc(er_inx, bus, stm32_i2c_er_irq_handler);
            mk_irq_enable(er_inx);
            i2c_er_irq_allocated[bus->bus_id] = TRUE;
        }
    }
    else
    {
        /* 禁用中断模式：释放 EV/ER IRQ */
        if (i2c_ev_irq_allocated[bus->bus_id])
        {
            I2C_ITConfig(i2c, I2C_IT_EVT, DISABLE);
            I2C_ITConfig(i2c, I2C_IT_BUF, DISABLE);

            int ev_inx = get_i2c_ev_irq_inx(bus->bus_id);
            if (ev_inx >= 0)
            {
                mk_irq_disable(ev_inx);
                mk_irq_free(ev_inx);
                i2c_ev_irq_allocated[bus->bus_id] = FALSE;
            }
        }

        if (i2c_er_irq_allocated[bus->bus_id])
        {
            I2C_ITConfig(i2c, I2C_IT_ERR, DISABLE);

            int er_inx = get_i2c_er_irq_inx(bus->bus_id);
            if (er_inx >= 0)
            {
                mk_irq_disable(er_inx);
                mk_irq_free(er_inx);
                i2c_er_irq_allocated[bus->bus_id] = FALSE;
            }
        }
    }

    return 0;
}

#else /* !CONFIG_I2C_INTERRUPT */

static int stm32_i2c_master_xfer_start(mk_i2c_bus_t *bus)
{
    (void)bus;
    return -ENOSYS;
}

static int stm32_i2c_set_mode(mk_i2c_bus_t *bus, int irq_mode)
{
    (void)bus;
    (void)irq_mode;
    return -ENOSYS;
}

#endif /* CONFIG_I2C_INTERRUPT */

/* ================================================================
 * 驱动操作接口表
 * ================================================================ */

static const mk_i2c_bus_ops_t stm32_i2c_ops = {
    .init              = stm32_i2c_init,
    .deinit            = stm32_i2c_deinit,
    .configure         = stm32_i2c_configure,
    .master_xfer_poll  = stm32_i2c_master_xfer_poll,
#if IS_ENABLED(CONFIG_I2C_INTERRUPT)
    .master_xfer_start = stm32_i2c_master_xfer_start,
    .set_mode          = stm32_i2c_set_mode,
#else
    .master_xfer_start = NULL,
    .set_mode          = NULL,
#endif
};

/* ================================================================
 * 各 I2C 总线静态实例
 * ================================================================ */

/* 由设备树 MK_HT_DRIVER_FOREACH 展开 */
#define MK_I2C_BUS_DECLARE(_id) \
    static mk_i2c_bus_t MK_CAT(i2c, _id, _bus);
MK_HT_DRIVER_FOREACH(MK_I2C_BUS_DECLARE);

/* ================================================================
 * 单个总线初始化
 * ================================================================ */

/**
 * @brief 初始化单个 I2C 总线实例并注册到核心层
 */
static void i2c_bus_init_one(mk_i2c_bus_t *bus, int bus_id, const char *name,
                              void *hw_base, mk_i2c_config_t cfg)
{
    bus->bus_id   = bus_id;
    bus->name     = name;
    bus->hw_base  = hw_base;
    bus->config   = cfg;
    bus->ops      = &stm32_i2c_ops;
    bus->irq_mode = 0;

    /* 注册总线（mk_i2c_bus_register 内部完成 chardev 注册） */
    mk_i2c_bus_register(bus);
}

/* ================================================================
 * 自动初始化入口
 * ================================================================ */

/**
 * @brief STM32 I2C 驱动总初始化
 *
 * 仅注册总线实例，GPIO 引脚配置延迟到 chardev open 时完成，
 * 以避免与 GPIO 子系统的 MK_INIT_HIGH_HAD 产生顺序依赖。
 */
static void i2c_stm32_init(void)
{
#define MK_I2C_BUS_INIT(_id) \
    i2c_bus_init_one(&MK_CAT(i2c, _id, _bus), _id, \
                      "i2c" MK_STR(_id), \
                      (void *)(uintptr_t)MK_HT_DRIVER_PROP_ELEM(_id, reg, 0, 0), \
                      MK_I2C_PER_INST_CONFIG(_id));
    MK_HT_DRIVER_FOREACH(MK_I2C_BUS_INIT);
}

MK_INIT_HIGH_HAD(i2c_stm32_init);
