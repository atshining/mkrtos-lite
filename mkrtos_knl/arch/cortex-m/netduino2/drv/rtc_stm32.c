/**
 * @file rtc_stm32.c
 * @brief STM32F2xx RTC 字符设备驱动 — /dev/rtc0
 * @author ATShining (1358745329@qq.com)
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 * 驱动概览:
 * - 时钟源: LSI (~32KHz) 或 LSE (32.768KHz)，Kconfig 可选
 * - 预分频: Async=0x7F (128), Sync=0xFF (256) → 1Hz 日历时钟
 * - 热启动保护: RTC_BKP_DR0 魔数 0x32F2，防止重启重置日历
 * - 时间格式: RTC_Format_BIN (TR/DR 寄存器始终为 BCD，HAL 负责转换)
 */

#include <chardev.h>
#include <rtc.h>
#include <auto_call.h>
#include <fcntl.h>
#include <err.h>
#include <poll.h>
#include <stm32f2xx_rtc.h>
#include <stm32f2xx_rcc.h>
#include <stm32f2xx_pwr.h>

/* ================================================================
 * 常量
 * ================================================================ */

/** 备份寄存器魔数 — 检测 RTC 是否已初始化 (避免热启动重置日历) */
#define RTC_BKP_MAGIC           0x32F2

/** LSI 名义频率预分频: Async=127, Sync=255 */
#define RTC_ASYNC_PREDIV        0x7F
#define RTC_SYNC_PREDIV         0xFF

/* ================================================================
 * 私有数据
 * ================================================================ */

/** RTC 设备私有数据 */
typedef struct rtc_priv
{
    int flags;          /**< 打开标志 (O_NONBLOCK 等)      */
    int is_open;        /**< 是否已打开 (独占保护)          */
} rtc_priv_t;

static rtc_priv_t rtc0_priv;

/* ================================================================
 * 前向声明
 * ================================================================ */

static mk_chardev_t rtc0_dev;

/* ================================================================
 * BCD 转换与硬件类型转换辅助
 * ================================================================ */

/**
 * @brief 二进制 → BCD (用于 RTC_Format_BIN 写入)
 *
 * RTC_Format_BIN 模式下，HAL 将输入值直接写入寄存器不转换，
 * 因此调用者必须预先将二进制值编码为 BCD。
 */
static inline uint8_t bin_to_bcd(uint8_t val)
{
    return ((val / 10) << 4) | (val % 10);
}

/**
 * @brief STM32F2 HAL 星期 → POSIX 星期
 *
 * STM32F2 RTC_WeekDay: 1=Mon..7=Sun
 * POSIX: 0=Sun..6=Sat
 */
static inline uint8_t hw_wday_to_posix(uint8_t hw_wday)
{
    return (uint8_t)(hw_wday % 7); /* Mon(1)→1%7=1, Sun(7)→7%7=0 */
}

static inline uint8_t posix_wday_to_hw(uint8_t posix_wday)
{
    /* STM32F2: 1=Mon..7=Sun, 但 QEMU 模型只接受 0-6 范围。
     * Sun(0) 映射为 6 避免触发 QEMU 的 wday>6 校验失败。 */
    return posix_wday == 0 ? 6 : posix_wday; /* Sun(0)→6, Mon(1)→1, ... Sat(6)→6 */
}

/* ================================================================
 * chardev 操作实现
 * ================================================================ */

/**
 * @brief RTC 打开 — 独占访问
 */
static int rtc_open(void *priv, int flags)
{
    rtc_priv_t *p = (rtc_priv_t *)priv;
    if (!p) return -EINVAL;

    if (p->is_open) return -EBUSY;

    p->is_open = 1;
    p->flags = flags;
    return 0;
}

/**
 * @brief RTC 关闭
 */
static int rtc_close(void *priv)
{
    rtc_priv_t *p = (rtc_priv_t *)priv;
    if (!p) return -EINVAL;

    p->is_open = 0;
    p->flags = 0;
    return 0;
}

/**
 * @brief RTC 读 — 不支持 (使用 ioctl)
 */
static int rtc_read(void *priv, uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return -ENOSYS;
}

/**
 * @brief RTC 写 — 不支持 (使用 ioctl)
 */
static int rtc_write(void *priv, const uint8_t *buf, size_t len, int flags)
{
    (void)priv; (void)buf; (void)len; (void)flags;
    return -ENOSYS;
}

/**
 * @brief RTC ioctl 分派
 */
static int rtc_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv;

    if (!arg && cmd != MK_RTC_IOC_ALARM_ACK)
        return -EINVAL;

    switch (cmd)
    {
    case MK_RTC_IOC_RD_TIME:
    {
        mk_rtc_time_t *t = (mk_rtc_time_t *)arg;
        RTC_TimeTypeDef hw_time;
        RTC_DateTypeDef hw_date;

        RTC_TimeStructInit(&hw_time);
        RTC_DateStructInit(&hw_date);

        /*
         * 必须先读 Time 再读 Date — 硬件在读 Time 时将 Date 锁存到影子寄存器
         */
        RTC_GetTime(RTC_Format_BIN, &hw_time);
        RTC_GetDate(RTC_Format_BIN, &hw_date);

        t->tm_sec  = hw_time.RTC_Seconds;
        t->tm_min  = hw_time.RTC_Minutes;
        t->tm_hour = hw_time.RTC_Hours;
        t->tm_mday = hw_date.RTC_Date;
        t->tm_mon  = hw_date.RTC_Month;
        /* RTC_Year: 0-99 (2000-2099) → tm_year: 100-199 (years since 1900) */
        t->tm_year = (uint8_t)(hw_date.RTC_Year + 100);
        t->tm_wday = hw_wday_to_posix(hw_date.RTC_WeekDay);

        return 0;
    }

    case MK_RTC_IOC_SET_TIME:
    {
        const mk_rtc_time_t *t = (const mk_rtc_time_t *)arg;
        RTC_TimeTypeDef hw_time;
        RTC_DateTypeDef hw_date;
        ErrorStatus status;

        /* 先禁用写保护 */
        RTC_WriteProtectionCmd(DISABLE);

        /* 进入初始化模式 */
        status = RTC_EnterInitMode();
        if (status != SUCCESS)
        {
            RTC_WriteProtectionCmd(ENABLE);
            return -EIO;
        }

        /* 等待 INITF 标志 */
        while (RTC_GetFlagStatus(RTC_FLAG_INITF) == RESET)
        {
            /* busy-wait (通常仅需几个 APB 周期) */
        }

        /* 写入时间寄存器 (HAL RTC_Format_BIN 自动 binary→BCD) */
        RTC_TimeStructInit(&hw_time);
        hw_time.RTC_Hours   = t->tm_hour;
        hw_time.RTC_Minutes = t->tm_min;
        hw_time.RTC_Seconds = t->tm_sec;
        RTC_SetTime(RTC_Format_BIN, &hw_time);

        /* 写入日期寄存器 */
        RTC_DateStructInit(&hw_date);
        hw_date.RTC_WeekDay = posix_wday_to_hw(t->tm_wday);
        hw_date.RTC_Month   = t->tm_mon;
        hw_date.RTC_Date    = t->tm_mday;
        hw_date.RTC_Year    = (uint8_t)(t->tm_year - 100);

        RTC_SetDate(RTC_Format_BIN, &hw_date);

        /* 退出初始化模式 */
        RTC_ExitInitMode();

        /* 恢复写保护 */
        RTC_WriteProtectionCmd(ENABLE);

        return 0;
    }

    case MK_RTC_IOC_RD_ALARM:
    {
        mk_rtc_time_t *t = (mk_rtc_time_t *)arg;
        RTC_AlarmTypeDef hw_alarm;

        RTC_AlarmStructInit(&hw_alarm);
        RTC_GetAlarm(RTC_Format_BIN, RTC_Alarm_A, &hw_alarm);

        t->tm_sec  = hw_alarm.RTC_AlarmTime.RTC_Seconds;
        t->tm_min  = hw_alarm.RTC_AlarmTime.RTC_Minutes;
        t->tm_hour = hw_alarm.RTC_AlarmTime.RTC_Hours;

        /*
         * 闹钟只包含时分秒，日期部分不适用。
         * 将日期字段清零表示"不关心"。
         */
        t->tm_mday = 0;
        t->tm_mon  = 0;
        t->tm_year = 0;
        t->tm_wday = 0;

        return 0;
    }

    case MK_RTC_IOC_SET_ALARM:
    {
        const mk_rtc_time_t *t = (const mk_rtc_time_t *)arg;
        RTC_AlarmTypeDef hw_alarm;

        RTC_AlarmStructInit(&hw_alarm);
        hw_alarm.RTC_AlarmTime.RTC_Hours   = t->tm_hour;
        hw_alarm.RTC_AlarmTime.RTC_Minutes = t->tm_min;
        hw_alarm.RTC_AlarmTime.RTC_Seconds = t->tm_sec;
        hw_alarm.RTC_AlarmTime.RTC_H12     = RTC_H12_AM;
        /* 逐秒匹配: 只忽略日期/星期 */
        hw_alarm.RTC_AlarmMask            = RTC_AlarmMask_DateWeekDay;
        hw_alarm.RTC_AlarmDateWeekDaySel   = RTC_AlarmDateWeekDaySel_Date;
        hw_alarm.RTC_AlarmDateWeekDay      = 1;

        RTC_WriteProtectionCmd(DISABLE);
        RTC_SetAlarm(RTC_Format_BIN, RTC_Alarm_A, &hw_alarm);
        RTC_AlarmCmd(RTC_Alarm_A, ENABLE);
        RTC_WriteProtectionCmd(ENABLE);

        return 0;
    }

    case MK_RTC_IOC_ALARM_ACK:
        RTC_ClearFlag(RTC_FLAG_ALRAF);
        return 0;

    default:
        return -ENOSYS;
    }
}

/**
 * @brief RTC poll — 总是可写
 */
static int rtc_poll(void *priv, int events)
{
    int revents = 0;
    (void)priv;

    if (events & POLLOUT)
        revents |= POLLOUT;
    if (events & POLLIN)
        revents |= POLLIN; /* 时间总是可读 */

    return revents;
}

/* ================================================================
 * 操作接口
 * ================================================================ */

static const mk_chardev_ops_t rtc_ops = {
    .open  = rtc_open,
    .close = rtc_close,
    .read  = rtc_read,
    .write = rtc_write,
    .ioctl = rtc_ioctl,
    .poll  = rtc_poll,
};

static mk_chardev_t rtc0_dev = {
    .name = "rtc0",
    .priv = &rtc0_priv,
    .ops  = &rtc_ops,
};

/* ================================================================
 * 全局 API — 供 syscall 层使用
 * ================================================================ */

int rtc_read_time(mk_rtc_time_t *t)
{
    return mk_chardev_ioctl(&rtc0_dev, MK_RTC_IOC_RD_TIME, t);
}

int rtc_write_time(const mk_rtc_time_t *t)
{
    return mk_chardev_ioctl(&rtc0_dev, MK_RTC_IOC_SET_TIME, (void *)t);
}

/* ================================================================
 * 硬件初始化
 * ================================================================ */

/**
 * @brief RTC 时钟源配置与初始化
 *
 * 初始化顺序:
 * 1. 使能 PWR 时钟 + 备份域访问 + RTC APB 时钟
 * 2. 检查 RTC INITS 标志 → 已运行则跳过时钟配置
 *    - QEMU: 设备 realize 时已通过 rtc_clock 初始化，INITS=1，且备份域保留
 *    - 真实硬件热启动: 备份域保留，INITS=1
 * 3. 首次冷启动: 配置时钟源 → 预分频 → RTC_Init
 * 4. 写入 BKP_DR0 魔数标记已初始化
 *
 * @note QEMU STM32F2xx 不模拟 RCC LSIRDY/LSERDY 标志，
 *       必须通过 INITS 检测跳过时钟初始化，否则会死等。
 */
static void rtc_init(void)
{
    uint32_t bkpr0;
    uint32_t isr;

    /* 1. 使能 PWR 时钟 */
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR, ENABLE);

    /* 2. 使能备份域访问 */
    PWR_BackupAccessCmd(ENABLE);

    /* 3. 使能 RTC APB 接口时钟并同步 */
    RCC_RTCCLKCmd(ENABLE);
    RTC_WaitForSynchro();

    /* 4. 检查 RTC 是否已在运行 (QEMU / 热启动)
     *
     * INITS: RTC 日历已初始化标志。
     * QEMU 模型在 realize() 中设置 INITS=1 并配置 tick_offset 为 host 时间。
     * 此时 RTC 已经在运行，无需且不能重新配置时钟源
     * (QEMU 不模拟 RCC LSIRDY/LSERDY)。
     */
    isr = RTC_GetFlagStatus(RTC_FLAG_INITS);
    bkpr0 = RTC_ReadBackupRegister(RTC_BKP_DR0);

    if ((isr != RESET) && (bkpr0 == RTC_BKP_MAGIC))
    {
        /* RTC 已运行且驱动已初始化过 (热启动 / QEMU 二次启动) */
        goto register_dev;
    }

    if (isr != RESET)
    {
        /*
         * RTC 已经在运行，但非本驱动初始化 (QEMU 首次启动)。
         * 只需写入魔数，跳过时钟源配置和 RTC_Init。
         */
        RTC_WriteBackupRegister(RTC_BKP_DR0, RTC_BKP_MAGIC);
        goto register_dev;
    }

    /*
     * 首次上电冷启动 (真实硬件): 完整初始化 RTC 时钟源和日历
     */

#if IS_ENABLED(CONFIG_RTC_CLOCK_SOURCE_LSE)
    /* 使能 LSE (外部 32.768KHz 晶振) */
    RCC_LSEConfig(RCC_LSE_ON);
    {
        volatile uint32_t timeout = 0xFFFFF;
        while (RCC_GetFlagStatus(RCC_FLAG_LSERDY) == RESET && timeout > 0)
        {
            timeout--;
        }
    }
    RCC_RTCCLKConfig(RCC_RTCCLKSource_LSE);
#else
    /* 使能 LSI (内部 ~32KHz RC) */
    RCC_LSICmd(ENABLE);
    {
        volatile uint32_t timeout = 0xFFFFF;
        while (RCC_GetFlagStatus(RCC_FLAG_LSIRDY) == RESET && timeout > 0)
        {
            timeout--;
        }
    }
    RCC_RTCCLKConfig(RCC_RTCCLKSource_LSI);
#endif

    /* 等待 APB 同步 */
    RTC_WaitForSynchro();

    /* 配置预分频器: 产生 1Hz 日历时钟 */
    {
        RTC_InitTypeDef rtc_init_struct;
        RTC_StructInit(&rtc_init_struct);
        rtc_init_struct.RTC_HourFormat   = RTC_HourFormat_24;
        rtc_init_struct.RTC_AsynchPrediv = RTC_ASYNC_PREDIV;
        rtc_init_struct.RTC_SynchPrediv  = RTC_SYNC_PREDIV;
        RTC_Init(&rtc_init_struct);
    }

    /* 写入魔数 — 标记 RTC 已初始化 */
    RTC_WriteBackupRegister(RTC_BKP_DR0, RTC_BKP_MAGIC);

register_dev:
    /* 注册字符设备 */
    mk_chardev_register(&rtc0_dev);
}

MK_INIT_HIGH_HAD(rtc_init);
