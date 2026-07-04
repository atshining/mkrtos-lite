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
#include <export_sym.h>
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

/**
 * @brief 直接控制台输出（绕过 klog，无阻塞）
 *
 * 仅执行 console 写入，不调用 mk_klog_write()，因此不会阻塞等待
 * flush 线程。专用于持有可能被 klog flush 路径依赖的锁（如 mem_chain
 * 互斥锁）的临界区调试输出。
 *
 * 函数签名与 mk_printk 一致，但输出不会持久化到 klog 文件。
 */
void mk_printk_direct(const char *fmt, ...)
{
    va_list args;
    umword_t state;
    char buf[CONFIG_PRINTK_CACHE_SIZE];

    state = mk_spinlock_lock(&lock);
    va_start(args, fmt);
    xvsnprintf(buf, CONFIG_PRINTK_CACHE_SIZE, fmt, args);
    va_end(args);
    mk_console_write((const uint8_t *)buf, strlen(buf));
    mk_spinlock_set(&lock, state);
}

MK_EXPORT_SYMBOL(mk_printk);
MK_EXPORT_SYMBOL(mk_printk_direct);
