/**
 * @file console.c
 * @author ATShining (1358745329@qq.com)
 * @brief 控制台驱动实现 - 带时间戳的输出
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <console.h>
#include <chardev.h>
#include <spinlock.h>
#include <per_cpu.h>
#include <arch.h>
#include <auto_call.h>
#include <xprintf.h>
#include <string.h>

/**
 * @brief 控制台关联的 UART 字符设备
 */
static chardev_t *console_uart;

/**
 * @brief 控制台自旋锁
 */
static spinlock_t console_lock;

/**
 * @brief 时间戳格式化缓存
 */
static char ts_cache[32];

/**
 * @brief 输出单个字符到控制台（直接透传，无时间戳）
 */
void console_putc(int c)
{
    uint8_t ch = (uint8_t)c;
    umword_t state;

    if (!console_uart)
    {
        return;
    }

    state = spinlock_lock(&console_lock);
    chardev_write(console_uart, &ch, 1, 0);
    spinlock_set(&console_lock, state);
}

/**
 * @brief 向控制台写数据（自动附加时间戳前缀）
 */
void console_write(const uint8_t *data, size_t len)
{
    int ts_len;
    umword_t state;

    if (!console_uart || !data || len == 0)
    {
        return;
    }

    state = spinlock_lock(&console_lock);

    /* 输出时间戳前缀: [tick_count] */
    xsprintf(ts_cache, "[%8d] ",
             pre_cpu_is_init() ? sys_tick_cnt_get() : 0);
    ts_len = strlen(ts_cache);
    chardev_write(console_uart, (const uint8_t *)ts_cache, (size_t)ts_len, 0);

    /* 输出数据 */
    chardev_write(console_uart, data, len, 0);

    spinlock_set(&console_lock, state);
}

/**
 * @brief 从控制台读取一个字符
 *
 * @return int 读取到的字符，无数据时返回-1
 */
int console_getc(void)
{
    uint8_t ch;
    int ret;

    if (!console_uart)
    {
        return -1;
    }

    ret = chardev_read(console_uart, &ch, 1, 0);
    if (ret <= 0)
    {
        return -1;
    }

    return (int)ch;
}

/**
 * @brief 控制台初始化
 */
static void console_init(void)
{
    spinlock_init(&console_lock);

    /* 查找 UART 设备并设置为阻塞模式 */
    console_uart = chardev_find("uart0");
    if (console_uart)
    {
        chardev_open(console_uart, 0);
    }
}

INIT_ONBOOT(console_init);
