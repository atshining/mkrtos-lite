/**
 * @file gt911.c
 * @author ATShining (1358745329@qq.com)
 * @brief GT911 电容触摸控制器驱动 — netduino2 (I2C1 + GPIOB pin 0)
 * @version 0.2
 * @date 2026-06-23
 *
 * @copyright Copyright (c) 2026
 *
 * 硬件连接 (QEMU netduino2):
 *   SCL     → I2C1 SCL (PB6)
 *   SDA     → I2C1 SDA (PB7)
 *   INT     → GPIOB pin 0 (低电平有效, 新数据就绪)
 *
 * 触控规格:
 *   类型:      电容触摸
 *   分辨率:    128×64 (映射到 OLED 显示区域)
 *   触控点数:  单点 (支持 MT 协议上报)
 *   I2C 地址:  0x5D (7-bit)
 *
 * 实现方式:
 *   - 支持两种模式:
 *     * 中断模式 (设备树 interrupt-mode): EXTI 下降沿触发,
 *       ISR 唤醒 workqueue，I2C 读在线程上下文中完成
 *     * 轮询模式 (默认): workqueue 延时工作项, 设备树 poll-interval 控制周期
 *   - 支持 MT 多点触控协议 (ABS_MT_POSITION_X/Y, ABS_MT_TRACKING_ID)
 *   - 支持错误计数和日志记录
 *   - 支持运行时 deinit
 */

#include <input_core.h>
#include <i2c_core.h>
#include <gpio_core.h>
#include <workqueue.h>
#include <irq.h>
#include <auto_call.h>
#include <err.h>
#include <string.h>
#include <util.h>
#include <printk.h>

#if IS_ENABLED(CONFIG_DRV_GT911)


/* HardTree */
#define MK_HT_COMPAT  goodix_gt911
#include "htree/mk_hardtree.h"
#include "htree/mk_hardtree_driver.h"
#define GT911_NODE  MK_HT_INST(goodix_gt911, 0)
#define __GT911_INTR MK_HT_NODE_HAS_PROP(GT911_NODE, interrupt_mode)
#if __GT911_INTR
#define GT911_INTR_ENABLED 1
#else
#define GT911_INTR_ENABLED 0
#endif

#if GT911_INTR_ENABLED
#include <stm32f2xx_exti.h>
#include <stm32f2xx_syscfg.h>
#include <stm32f2xx_rcc.h>

#endif

/* ================================================================
 * GT911 寄存器地址和常量
 * ================================================================ */

#define GT911_I2C_ADDR            ((uint8_t)MK_HT_NODE_PROP_ELEM(GT911_NODE, reg, 0, 0))

#define GT911_REG_PRODUCT_ID      0x8047 //!< 产品 ID (固定 "911")
#define GT911_REG_CONFIG_VERSION  0x8040 //!< 配置版本号
#define GT911_REG_CONFIG_START    0x8047 //!< 配置区域起始
#define GT911_REG_TOUCH_STATUS    0x814E //!< 触控状态寄存器
#define GT911_REG_TOUCH_POINTS    0x814F //!< 触控点数
#define GT911_REG_POINT_DATA      0x8140 //!< 触控点 0 数据 (8 字节)

/* 触控状态寄存器标志 */
#define GT911_STATUS_BUFFER_READY  0x80 //!< bit7: 数据就绪
#define GT911_STATUS_HAVE_POINTS   0x08 //!< bit3: 有触控点

/* 触控点数据字段偏移 */
#define GT911_POINT_TRACK_ID  0    //!< track_id (0=按下, 0xFF=抬起)
#define GT911_POINT_X_L       1    //!< X 坐标低字节
#define GT911_POINT_X_H       2    //!< X 坐标高 nibble
#define GT911_POINT_Y_L       3    //!< Y 坐标低字节
#define GT911_POINT_Y_H       4    //!< Y 坐标高 nibble
#define GT911_POINT_SIZE_L    5    //!< 触摸区域低字节
#define GT911_POINT_SIZE_H    6    //!< 触摸区域高字节
#define GT911_POINT_DATA_LEN  8    //!< 单点数据长度

/* 轮询周期 */
#define GT911_POLL_INTERVAL_MS  ((int)MK_HT_NODE_PROP_ELEM(GT911_NODE, poll_interval, 0, 0))
#define GT911_POLL_INTERVAL_NS  (GT911_POLL_INTERVAL_MS * 1000000ULL)

/*
 * EXTI 中断配置 — 运行时从设备树计算
 * irq-gpios = <&gpiox pin>, irq = <N>
 * EXTI_Line = (1 << pin), EXTI_PortSource = chip_id, EXTI_PinSource = pin
 */
static uint32_t gt911_exti_line;     /* EXTI_LineX = (1 << pin) */
static uint8_t  gt911_exti_port;     /* EXTI_PortSourceGPIOx = chip_id */
static uint8_t  gt911_exti_pin_src;  /* EXTI_PinSourceX = pin */
static int      gt911_irq_inx;       /* NVIC IRQ number */

/* 错误计数阈值 */
#define GT911_MAX_CONSECUTIVE_ERRORS  10    //!< 连续错误超过此值时暂停轮询

/* ================================================================
 * GT911 默认配置数据 (简化版, 与 QEMU 模拟兼容)
 * ================================================================ */

/**
 * GT911 配置表 (184 字节, 从寄存器 0x8047 开始)
 *
 * 注: QEMU 模拟不实际使用此配置，但写入配置是实际硬件的必要步骤。
 *     此处提供最小化配置以确保与真实硬件的兼容性。
 */
static const uint8_t gt911_default_config[] = {
    0x39, 0x31, 0x31,        /* 0x8047: Product ID "911" */
    0x00, 0x00,              /* 0x804A: Firmware version */
    0x00, 0x00,              /* 0x804C: Resolution X (由后续初始化设置) */
    0x00, 0x00,              /* 0x804E: Resolution Y */
    0x03,                    /* 0x8050: Output max touch number */
    0x00,                    /* 0x8051: Module switch 1 */
    0x00,                    /* 0x8052: Module switch 2 */
    0x01,                    /* 0x8053: Shake count */
    0x00,                    /* 0x8054: Filter */
    0x08,                    /* 0x8055: Large touch */
    0x00,                    /* 0x8056: Noise reduction */
    0x20,                    /* 0x8057: Screen touch level */
    0x30,                    /* 0x8058: Screen leave level */
    0x00,                    /* 0x8059: Low power control */
    0x80, 0x00,              /* 0x805A: Refresh rate */
    0x05,                    /* 0x805C: X threshold */
    0x05,                    /* 0x805D: Y threshold */
    0x00,                    /* 0x805E: X speed limit */
    0x00,                    /* 0x805F: Y speed limit */
    0x28,                    /* 0x8060: Space (top-bottom edge) */
    0x12,                    /* 0x8061: Space (left-right edge) */
    0x02,                    /* 0x8062: Mini filter */
    0x00,                    /* 0x8063: Stretch R0 */
    0x00,                    /* 0x8064: Stretch R1 */
    0x00,                    /* 0x8065: Stretch R2 */
    0x00,                    /* 0x8066: Stretch RM */
    0x00,                    /* 0x8067: Drv group A num */
    0x00,                    /* 0x8068: Drv group B num */
    0x00,                    /* 0x8069: Sensor num */
    0x00, 0x00, 0x00, 0x00,  /* 0x806A: Frequency hopping */
    0x00,                    /* 0x806E: Frequency hopping host */
    0x00,                    /* 0x806F: Key map */
};

/* ================================================================
 * 静态分配
 * ================================================================ */

/** 环形缓冲区 (32 个事件) */
static mk_input_event_t gt911_ev_buf[16];

/** 缓存的 I2C/GPIO 指针 (init 时填充) */
static mk_i2c_bus_t   *gt911_i2c   = NULL;
static mk_gpio_chip_t *gt911_gpio = NULL;

/** 工作队列和轮询工作项 */
static mk_workqueue_t  gt911_wq;
static mk_work_item_t  gt911_work;

/** 轮询周期性定时器 (在 timer ISR 中调度 work) */
static mk_timer_t      gt911_poll_timer;

/**
 * @brief 周期性定时器回调 (SysTick ISR 上下文)
 * 调度工作项到 worker 线程执行 I2C 读取.
 */
static bool_t gt911_poll_timer_cb(mk_timer_t *tmr, void *arg)
{
    (void)tmr;
    (void)arg;
    mk_schedule_work_from_isr(&gt911_wq, &gt911_work);
    return TRUE; /* 保持周期性 */
}

/** 上次触控状态 (用于检测按下/抬起/移动) */
static bool_t   gt911_last_touched = FALSE;
static uint16_t gt911_last_x = 0;
static uint16_t gt911_last_y = 0;

/** 驱动初始化完成标志 */
static bool_t   gt911_initialized = FALSE;

/** 错误计数 */
static uint32_t gt911_i2c_errors     = 0;  //!< I2C 传输错误次数
static uint32_t gt911_gpio_errors    = 0;  //!< GPIO 读取错误次数
static uint32_t gt911_consecutive_errs = 0; //!< 连续错误计数
static uint32_t gt911_events_reported  = 0; //!< 上报事件总数

/**
 * @brief GT911 输入设备实例
 */
static mk_input_dev_t gt911_input_dev = {
    .name     = "input0",
    .info = {
        .name        = "GT911 Touchscreen",
        .ev_bitmask  = (1U << EV_SYN) | (1U << EV_KEY) | (1U << EV_ABS),
        .abs_max     = { 127, 63, 127, 63 },
        .abs_min     = { 0, 0, 0, 0 },
    },
    .ev_buf   = gt911_ev_buf,
    .buf_size = (int)ARRARY_LEN(gt911_ev_buf),
};

/* ================================================================
 * I2C 辅助函数
 * ================================================================ */

/**
 * @brief 从 GT911 寄存器读取数据
 *
 * GT911 使用 16-bit 寄存器地址空间。
 * 协议: 先写 2 字节地址（带 STOP），再单独发起读传输。
 *
 * 注: 不使用 I2C_M_NOSTOP (combined repeated-start) 因为部分
 *     模拟环境对 repeated-start 支持有限。
 *     GT911 在 I2C_START_RECV 时保留 reg_addr，因此两步传输可行。
 *
 * @param reg  16-bit 寄存器地址
 * @param buf  输出缓冲区
 * @param len  读取字节数
 * @return 0 成功，负值失败
 */
static int gt911_read_reg(uint16_t reg, uint8_t *buf, size_t len)
{
    uint8_t addr[2];
    mk_i2c_msg_t msg;
    mk_i2c_transfer_t xfer;
    int ret;

    if (!gt911_i2c || !buf || len == 0)
    {
        return -EINVAL;
    }

    addr[0] = (uint8_t)((reg >> 8) & 0xFF); /* 高字节在前 */
    addr[1] = (uint8_t)(reg & 0xFF);

    /* 第一步: 写寄存器地址 (带 STOP, 无 NOSTOP) */
    msg.addr  = GT911_I2C_ADDR;
    msg.flags = 0; /* 写 */
    msg.len   = 2;
    msg.buf   = addr;

    xfer.msgs = &msg;
    xfer.num  = 1;

    ret = mk_chardev_ioctl(&gt911_i2c->dev, MK_I2C_IOC_TRANSFER, &xfer);
    if (ret < 0)
    {
        gt911_i2c_errors++;
        return ret;
    }
    if (ret != 2) /* 期望: 2 字节地址 */
    {
        gt911_i2c_errors++;
        return -EIO;
    }

    /* 第二步: 读数据 (GT911 保留 reg_addr, 从此地址开始读) */
    msg.addr  = GT911_I2C_ADDR;
    msg.flags = I2C_M_RD;
    msg.len   = (uint16_t)len;
    msg.buf   = buf;

    xfer.msgs = &msg;
    xfer.num  = 1;

    ret = mk_chardev_ioctl(&gt911_i2c->dev, MK_I2C_IOC_TRANSFER, &xfer);
    if (ret < 0)
    {
        gt911_i2c_errors++;
        return ret;
    }
    if (ret != (int)len)
    {
        gt911_i2c_errors++;
        return -EIO;
    }

    return 0;
}

/**
 * @brief 向 GT911 寄存器写入数据
 *
 * 单次消息传输：写 (2 字节地址 + 数据)。
 *
 * @param reg  16-bit 寄存器地址
 * @param buf  数据缓冲区
 * @param len  写入字节数
 * @return 0 成功，负值失败
 */
static int gt911_write_reg(uint16_t reg, const uint8_t *buf, size_t len)
{
    uint8_t tx[2 + 16]; /* 最多 16 字节数据 */
    mk_i2c_msg_t msg;
    mk_i2c_transfer_t xfer;
    int ret;

    if (!gt911_i2c || !buf || len == 0 || len > 16)
    {
        return -EINVAL;
    }

    tx[0] = (uint8_t)((reg >> 8) & 0xFF); /* 高字节在前 */
    tx[1] = (uint8_t)(reg & 0xFF);
    memcpy(tx + 2, buf, len);

    msg.addr  = GT911_I2C_ADDR;
    msg.flags = 0;
    msg.len   = (uint16_t)(2 + len);
    msg.buf   = tx;

    xfer.msgs = &msg;
    xfer.num  = 1;

    ret = mk_chardev_ioctl(&gt911_i2c->dev, MK_I2C_IOC_TRANSFER, &xfer);
    if (ret < 0)
    {
        gt911_i2c_errors++;
        return ret;
    }

    if (ret != (int)(2 + len))
    {
        gt911_i2c_errors++;
        return -EIO;
    }

    return 0;
}

/* ================================================================
 * 触控数据处理 — MT 协议
 * ================================================================ */

/**
 * @brief 解析触控点数据并上报事件 (支持 MT 协议)
 *
 * 事件序列:
 *   按下:  EV_ABS/ABS_MT_TRACKING_ID/0
 *          EV_ABS/ABS_MT_POSITION_X/x
 *          EV_ABS/ABS_MT_POSITION_Y/y
 *          EV_KEY/BTN_TOUCH/1
 *          EV_SYN
 *   移动:  EV_ABS/ABS_MT_POSITION_X/x
 *          EV_ABS/ABS_MT_POSITION_Y/y
 *          EV_SYN
 *   抬起:  EV_ABS/ABS_MT_TRACKING_ID/-1
 *          EV_KEY/BTN_TOUCH/0
 *          EV_SYN
 *
 * @param data 8 字节触控点数据 (寄存器 0x8140-0x8147)
 */
static void gt911_process_point(const uint8_t *data)
{
    uint8_t  track_id;
    uint16_t x, y;
    bool_t   touched;
    bool_t   events_sent = FALSE;

    track_id = data[GT911_POINT_TRACK_ID];

    if (track_id == 0)
    {
        /* 触控按下或移动 */
        x = (uint16_t)(data[GT911_POINT_X_L] |
                       (data[GT911_POINT_X_H] << 8));
        y = (uint16_t)(data[GT911_POINT_Y_L] |
                       (data[GT911_POINT_Y_H] << 8));
#if IS_ENABLED(CONFIG_KNL_TEST)
        {
            static int cnt = 0;
            if (++cnt >= 40) {  /* 50ms × 40 = 2s */
                mk_printk("gt911: id=%d x=%u y=%u\n", track_id, x, y);
                cnt = 0;
            }
        }
#endif
        touched = TRUE;
    }
    else if (track_id == 0xFF)
    {
        /* 触控抬起 */
        x = gt911_last_x;
        y = gt911_last_y;
        touched = FALSE;
    }
    else
    {
        /* 未知 track_id, 忽略 */
        return;
    }

    if (touched)
    {
        if (!gt911_last_touched)
        {
            /* 新的按下: 上报 MT 追踪 ID + 坐标 + 按键 */
            mk_input_report_event(&gt911_input_dev, EV_ABS,
                               ABS_MT_TRACKING_ID, 0);
            mk_input_report_event(&gt911_input_dev, EV_ABS,
                               ABS_MT_POSITION_X, (int32_t)x);
            mk_input_report_event(&gt911_input_dev, EV_ABS,
                               ABS_MT_POSITION_Y, (int32_t)y);
            mk_input_report_event(&gt911_input_dev, EV_KEY, BTN_TOUCH, 1);
            events_sent = TRUE;
        }
        else if (x != gt911_last_x || y != gt911_last_y)
        {
            /* 移动: 仅上报坐标更新 */
            mk_input_report_event(&gt911_input_dev, EV_ABS,
                               ABS_MT_POSITION_X, (int32_t)x);
            mk_input_report_event(&gt911_input_dev, EV_ABS,
                               ABS_MT_POSITION_Y, (int32_t)y);
            events_sent = TRUE;
        }
        /* 坐标未变化 — 无需上报事件 */

        gt911_last_x = x;
        gt911_last_y = y;
    }
    else
    {
        if (gt911_last_touched)
        {
            /* 抬起: 上报 MT 追踪 ID = -1 + 按键释放 */
            mk_input_report_event(&gt911_input_dev, EV_ABS,
                               ABS_MT_TRACKING_ID, -1);
            mk_input_report_event(&gt911_input_dev, EV_KEY, BTN_TOUCH, 0);
            events_sent = TRUE;
        }
        /* 未按下也无抬起 — 不产生事件 */
    }

    /* 仅在有事件上报时才发送帧同步 */
    if (events_sent)
    {
        mk_input_report_syn(&gt911_input_dev);
        gt911_events_reported += 1;
    }

    gt911_last_touched = touched;
}

/* ================================================================
 * 轮询工作函数
 * ================================================================ */

/**
 * @brief 读取并处理 GT911 触控数据
 *
 * 从 I2C 读取触控点数据并上报事件。
 * @return TRUE 处理了触控数据, FALSE 无数据或出错
 */
static bool_t gt911_read_and_process(void)
{
    uint8_t data[GT911_POINT_DATA_LEN];
    int ret;

    /* 清除状态寄存器 (写 0 清除 INT) */
    {
        uint8_t zero = 0x00;
        ret = gt911_write_reg(GT911_REG_TOUCH_STATUS, &zero, 1);
        if (ret < 0)
        {
            gt911_consecutive_errs++;
            return FALSE;
        }
    }

    /* 读取触控点数据 */
    ret = gt911_read_reg(GT911_REG_POINT_DATA, data, GT911_POINT_DATA_LEN);
    if (ret < 0)
    {
        gt911_consecutive_errs++;
        return FALSE;
    }

    /* 成功 — 重置连续错误计数 */
    gt911_consecutive_errs = 0;

    /* 处理触控数据 */
    gt911_process_point(data);
    return TRUE;
}

/**
 * @brief 轮询 GT911 触控状态 (轮询模式)
 *
 * 读取 GPIOB pin 0 (INT) 电平:
 * - 低电平: 有新数据 → 读取并处理
 * - 高电平: 若之前有触控，读取数据检测抬起
 *
 * 完成后自调度 50ms 后再次执行。
 */
static void gt911_poll_func(mk_work_item_t *work)
{
    uint8_t pin_val = 0;
    int ret;

    (void)work;

    if (!gt911_gpio || !gt911_i2c)
    {
        return;
    }

    /* 每秒 (20 次 × 50ms) 打印一次调试信息 */
    {
    }

    /* 连续错误过多时重置计数 */
    if (gt911_consecutive_errs >= GT911_MAX_CONSECUTIVE_ERRORS)
    {
        gt911_consecutive_errs = 0;
    }

    /* 读取 INT 引脚 */
    ret = gt911_gpio->ops->read_pin(gt911_gpio, 0, &pin_val);
    if (ret < 0)
    {
        gt911_gpio_errors++;
        return;
    }

    if (pin_val == 0)
    {
        gt911_read_and_process();
    }
    else if (gt911_last_touched)
    {
        gt911_read_and_process();
    }

}

/* ================================================================
 * 中断处理 (仅 CONFIG_DRV_GT911_INTERRUPT 启用时编译)
 * ================================================================ */


/* HardTree */


#if GT911_INTR_ENABLED

/**
 * @brief EXTI0 中断服务例程
 *
 * 清除 EXTI 挂起标志，通过 mk_schedule_work_from_isr 唤醒
 * workqueue worker 在中断上下文外完成 I2C 通信。
 */
static void gt911_intr_handler(mk_irq_entry_t *irq)
{
    (void)irq;

    /* 清除 EXTI 挂起标志 */
    EXTI_ClearITPendingBit(gt911_exti_line);

    /* 在线程上下文中调度 I2C 读取工作 */
    mk_schedule_work_from_isr(&gt911_wq, &gt911_work);
}

/**
 * @brief 中断模式下的工作函数
 *
 * 仅在 ISR 唤醒时运行，执行一次触控数据读取后即返回
 * (不自调度)。
 *
 * 此外，若上次触控处于活跃状态且无新事件，额外检测抬起。
 */
static void gt911_intr_work_func(mk_work_item_t *work)
{
    uint8_t pin_val = 0;
    int ret;

    (void)work;

    if (!gt911_gpio || !gt911_i2c)
    {
        return;
    }

    /* 确认 INT 仍为低电平 (防抖) */
    ret = gt911_gpio->ops->read_pin(gt911_gpio, 0, &pin_val);
    if (ret < 0)
    {
        gt911_gpio_errors++;
        return;
    }

    if (pin_val == 0)
    {
        gt911_read_and_process();
    }
    else if (gt911_last_touched)
    {
        /* 检测抬起事件 */
        gt911_read_and_process();
    }
}

#endif /* CONFIG_DRV_GT911_INTERRUPT */

/* ================================================================
 * 自动初始化与去初始化
 * ================================================================ */

/**
 * @brief GT911 驱动去初始化
 *
 * 停止轮询/中断，释放 IRQ，关闭 I2C，清理状态。
 * 可由系统关闭流程或测试代码调用。
 */
static void gt911_drv_deinit(void)
{
    if (!gt911_initialized)
    {
        return;
    }

    mk_printk("gt911: deinit (events=%lu, i2c_errs=%lu)\n",
           (unsigned long)gt911_events_reported,
           (unsigned long)gt911_i2c_errors);


/* HardTree */


#if GT911_INTR_ENABLED
    /* 禁用并释放 EXTI 中断 */
    mk_irq_disable(gt911_irq_inx);
    mk_irq_free(gt911_irq_inx);

    /* 禁用 EXTI 线 */
    {
        EXTI_InitTypeDef exti_init;
        exti_init.EXTI_Line    = gt911_exti_line;
        exti_init.EXTI_Mode    = EXTI_Mode_Interrupt;
        exti_init.EXTI_Trigger = EXTI_Trigger_Falling;
        exti_init.EXTI_LineCmd = DISABLE;
        EXTI_Init(&exti_init);
    }
#endif

    /* 取消待处理的工作项 */
    mk_cancel_work(&gt911_work);

    /* 销毁工作队列 */
    mk_workqueue_deinit(&gt911_wq);

    /* 关闭 I2C */
    if (gt911_i2c)
    {
        mk_chardev_close(&gt911_i2c->dev);
    }

    /* 清理状态 */
    gt911_i2c        = NULL;
    gt911_gpio      = NULL;
    gt911_initialized = FALSE;
    gt911_last_touched = FALSE;
}

/**
 * @brief GT911 驱动初始化
 *
 * 查找 I2C1 和 GPIOB，初始化硬件，写入配置，验证设备，
 * 注册输入设备，启动轮询/中断工作。
 *
 * 优先级 104 (MK_INIT_ONBOOT) — 晚于 I2C/GPIO 驱动注册 (103)，
 * 确保 i2c_bus_find_by_name / gpio_chip_find_by_name 能找到对应设备。
 */
static void gt911_drv_init(void)
{
    int ret;

    /* 1. 查找 I2C1 总线 */
    gt911_i2c = i2c_bus_find_by_name(MK_HT_NODE_PROP(GT911_NODE, bus));
    if (!gt911_i2c)
    {
        mk_printk("gt911: I2C1 (i2c0) not found\n");
        return;
    }

    /* 2. 查找 GPIOB 芯片 */
    gt911_gpio = mk_gpio_chip_find((int)MK_HT_NODE_PROP_ELEM(\
            MK_HT_NODE_PROP_ELEM(GT911_NODE, irq_gpios, 0, 0), port_source, 0, 0));
    if (!gt911_gpio)
    {
        mk_printk("gt911: GPIO chip for irq not found\n");
        return;
    }

    /* 从设备树计算 EXTI 配置:
     * irq-gpios = <&gpiox pin> → EXTI_Line=(1<<pin), PortSource=chip_id, PinSource=pin
     * irq = <N> → NVIC IRQ number */
    {
        int chip = (int)MK_HT_NODE_PROP_ELEM(
                       MK_HT_NODE_PROP_ELEM(GT911_NODE, irq_gpios, 0, 0),
                       port_source, 0, 0);
        int pin  = (int)MK_HT_NODE_PROP_ELEM(GT911_NODE, irq_gpios, 0, 1);
        gt911_exti_line   = (uint32_t)(1 << pin);
        gt911_exti_port   = (uint8_t)chip;
        gt911_exti_pin_src = (uint8_t)pin;
        gt911_irq_inx     = (int)MK_HT_NODE_PROP_ELEM(GT911_NODE, irq, 0, 0);
    }

    /* 3. 打开 I2C1 chardev (触发硬件初始化: 时钟、GPIO 引脚) */
    ret = mk_chardev_open(&gt911_i2c->dev, 0);
    if (ret < 0)
    {
        mk_printk("gt911: I2C1 open failed: %d\n", ret);
        return;
    }

    /* 4. 配置 GPIOB pin 0 为输入模式 (上拉, 用于检测 INT 低电平) */
    {
        mk_gpio_pin_config_t pin_cfg = {
            .pin   = (uint8_t)MK_HT_NODE_PROP_ELEM(GT911_NODE, irq_gpios, 0, 1),
            .mode  = 0x00, /* GPIO_Mode_IN */
            .otype = 0x00, /* GPIO_OType_PP */
            .speed = 0x00, /* GPIO_Speed_2MHz */
            .pupd  = 0x01, /* GPIO_PuPd_UP */
            .af    = 0,
        };
        ret = gt911_gpio->ops->configure_pin(gt911_gpio, &pin_cfg);
        if (ret < 0)
        {
            mk_printk("gt911: GPIOB pin 0 config failed: %d\n", ret);
            goto err_close_i2c;
        }
    }

    /* 5. 验证设备: 读取 Product ID (应返回 "911") */
    {
        uint8_t pid[3] = { 0 };

        ret = gt911_read_reg(GT911_REG_PRODUCT_ID, pid, 3);
        if (ret < 0)
        {
            mk_printk("gt911: product ID read failed: %d\n", ret);
            goto err_close_i2c;
        }

        if (pid[0] != '9' || pid[1] != '1' || pid[2] != '1')
        {
            mk_printk("gt911: invalid product ID: %c%c%c\n",
                   pid[0], pid[1], pid[2]);
            goto err_close_i2c;
        }

        mk_printk("gt911: device found (ID: %c%c%c)\n",
               pid[0], pid[1], pid[2]);
    }

    /* 6. 写入 GT911 配置 (兼容真实硬件, QEMU 模拟忽略) */
    {
        /*
         * GT911 配置文件通常为 184 字节，位于寄存器 0x8047 起始。
         * 对于 QEMU，此写入无实际效果但不会出错。
         * 对于真实硬件，需要写入完整配置文件。
         *
         * 此处以 16 字节块写入最小化配置。
         */
        size_t cfg_len = sizeof(gt911_default_config);
        size_t offset = 0;

        while (offset < cfg_len)
        {
            size_t chunk = cfg_len - offset;
            if (chunk > 16) chunk = 16;

            ret = gt911_write_reg(GT911_REG_CONFIG_START + (uint16_t)offset,
                                  gt911_default_config + offset, chunk);
            if (ret < 0)
            {
                /*
                 * QEMU 模拟的 GT911 对配置写入返回成功但忽略内容。
                 * 配置写入失败非致命——继续初始化。
                 */
                mk_printk("gt911: config write at 0x%04x failed: %d "
                       "(continuing)\n",
                       GT911_REG_CONFIG_START + (uint16_t)offset, ret);
                break;
            }
            offset += chunk;
        }
    }

    /* 7. 初始化工作队列 */
    ret = mk_workqueue_init(&gt911_wq, "gt911", 2, 1024 + 512);
    if (ret < 0)
    {
        mk_printk("gt911: workqueue init failed: %d\n", ret);
        goto err_close_i2c;
    }

    /* 8. 注册输入设备 (注册 chardev /dev/input0) */
    ret = mk_input_dev_register(&gt911_input_dev);
    if (ret < 0)
    {
        mk_printk("gt911: mk_input_dev_register failed: %d\n", ret);
        goto err_deinit_wq;
    }

    /* 8b. 启用阻塞读取模式 (mk_sem_init read_sem) */
    mk_input_dev_enable_blocking(&gt911_input_dev);

    /* 9. 根据配置选择中断或轮询模式 */

/* HardTree */


#if GT911_INTR_ENABLED
    {
        /* ---- 中断模式 ---- */
        bool_t irq_ok;

        RCC_APB2PeriphClockCmd(RCC_APB2Periph_SYSCFG, ENABLE);
        SYSCFG_EXTILineConfig(gt911_exti_port, gt911_exti_pin_src);

        {
            EXTI_InitTypeDef exti_init;
            exti_init.EXTI_Line    = gt911_exti_line;
            exti_init.EXTI_Mode    = EXTI_Mode_Interrupt;
            exti_init.EXTI_Trigger = EXTI_Trigger_Falling;
            exti_init.EXTI_LineCmd = ENABLE;
            EXTI_Init(&exti_init);
        }

        irq_ok = mk_irq_alloc(gt911_irq_inx, &gt911_input_dev,
                           gt911_intr_handler);
        if (!irq_ok)
        {
            mk_printk("gt911: mk_irq_alloc(EXTI0) failed\n");
            goto err_deinit_wq;
        }

        mk_irq_enable(gt911_irq_inx);
        mk_work_item_init(&gt911_work, gt911_intr_work_func, 0);

        gt911_initialized = TRUE;
        mk_printk("gt911: driver initialized (interrupt mode, EXTI0)\n");
        mk_printk("gt911: WARNING — QEMU does not simulate EXTI, "
               "interrupt mode will NOT work on QEMU\n");
        return;
    }
#else
    {
        /* ---- 轮询模式: 仅初始化工作项, 调度推迟到 MK_INIT_STAGE1 ---- */
        mk_work_item_init(&gt911_work, gt911_poll_func, 0);
        gt911_initialized = TRUE;
        mk_printk("gt911: driver initialized (poll start deferred)\n");
        return;
    }
#endif

err_deinit_wq:
    mk_workqueue_deinit(&gt911_wq);

err_close_i2c:
    mk_chardev_close(&gt911_i2c->dev);
    gt911_i2c = NULL;
    gt911_gpio = NULL;
}

MK_INIT_ONBOOT(gt911_drv_init);

/*
 * 重新注册轮询定时器 (mk_timer_subsys_reset 后恢复).
 */
void gt911_poll_timer_restart(void)
{
#if !GT911_INTR_ENABLED
    if (!gt911_initialized)
        return;
    mk_timer_start_periodic(&gt911_poll_timer, GT911_POLL_INTERVAL_NS);
#endif
}

/*
 * 轮询启动 — MK_INIT_STAGE2 (109).
 */
#if !GT911_INTR_ENABLED
static void gt911_poll_start(void)
{
    if (!gt911_initialized)
        return;

    mk_timer_init(&gt911_poll_timer, gt911_poll_timer_cb, NULL);
    mk_timer_start_periodic(&gt911_poll_timer, GT911_POLL_INTERVAL_NS);

    mk_printk("gt911: polling timer started @ %dms\n", GT911_POLL_INTERVAL_MS);
}
MK_INIT_STAGE2(gt911_poll_start);
#endif

#endif /* CONFIG_DRV_GT911 */
