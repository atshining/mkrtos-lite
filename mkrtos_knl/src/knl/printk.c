/**
 * @file mk_printk.c
 * @author ATShining (1358745329@qq.com)
 * @brief 内核日志输出 - 通过控制台驱动输出
 * @version 0.1
 * @date 2023-09-14
 *
 * @copyright Copyright (c) 2023
 *
 */

#include <printk.h>
#include <spinlock.h>
#include <stdarg.h>
#include <xprintf.h>
#include <console.h>
#include <thread.h>
#include <per_cpu.h>
#include <string.h>
#if IS_ENABLED(CONFIG_KLOG)
#include <klog.h>
#endif

static mk_spinlock_t lock;

/**
 * @brief 发送一个字符
 *
 * @param c
 */
void mk_putc(int c)
{
    mk_console_putc(c);
}

/**
 * @brief 发送字节数组
 *
 * @param data 数据指针
 * @param len 长度
 */
void mk_put_bytes(const uint8_t *data, size_t len)
{
    mk_console_write(data, len);
}

/**
 * @brief 获取一个输入字符
 *
 * @return int 读取到的字符，无数据时返回-1
 */
int mk_getc(void)
{
    return mk_console_getc();
}

/**
 * @brief 打印内核信息
 *
 * @param fmt 格式化字符串
 * @param ... 可变参数
 */
void mk_printk(const char *fmt, ...)
{
    va_list args;
    umword_t state = 0;
    mk_thread_t *cut_th = mk_thread_get_current();
#if IS_ENABLED(CONFIG_KLOG)
    /* klog 开启时用栈上 buffer，spinlock 释放后仍安全（其他线程不可访问） */
    char buf[CONFIG_PRINTK_CACHE_SIZE];
#else
    /* klog 关闭时用静态 buffer，省栈空间 */
    static char buf[CONFIG_PRINTK_CACHE_SIZE];
#endif

    state = mk_spinlock_lock(&lock);

    /* 格式化用户消息 */
    va_start(args, fmt);
    xvsnprintf(buf, CONFIG_PRINTK_CACHE_SIZE, fmt, args);
    va_end(args);

    /* 通过控制台输出（控制台自动附加时间戳前缀） */
    mk_console_write((const uint8_t *)buf, strlen(buf));

    mk_spinlock_set(&lock, state);

#if IS_ENABLED(CONFIG_KLOG)
    mk_klog_write(MK_KLOG_INFO, "PRINTK", "%s", buf);
#endif
}

/**
 * @brief 打印内核信息并换行
 *
 * @param fmt 格式化字符串
 * @param ... 可变参数
 */
void mk_printkln(const char *fmt, ...)
{
    va_list args;
    umword_t state = 0;
    mk_thread_t *cut_th = mk_thread_get_current();
    int msg_len;
#if IS_ENABLED(CONFIG_KLOG)
    char buf[CONFIG_PRINTK_CACHE_SIZE];
#else
    static char buf[CONFIG_PRINTK_CACHE_SIZE];
#endif

    state = mk_spinlock_lock(&lock);

    /* 格式化用户消息 */
    va_start(args, fmt);
    xvsnprintf(buf, CONFIG_PRINTK_CACHE_SIZE, fmt, args);
    va_end(args);

    /* 追加 \n */
    msg_len = strlen(buf);
    buf[msg_len] = '\n';
    buf[msg_len + 1] = '\0';

    /* 通过控制台输出（控制台自动附加时间戳前缀） */
    mk_console_write((const uint8_t *)buf, strlen(buf));

    mk_spinlock_set(&lock, state);

#if IS_ENABLED(CONFIG_KLOG)
    mk_klog_write(MK_KLOG_INFO, "PRINTK", "%s", buf);
#endif
}
