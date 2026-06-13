/**
 * @file printk.c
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

static spinlock_t lock;
static char print_cache[CONFIG_PRINTK_CACHE_SIZE];

/**
 * @brief 发送一个字符
 *
 * @param c
 */
void putc(int c)
{
    console_putc(c);
}

/**
 * @brief 发送字节数组
 *
 * @param data 数据指针
 * @param len 长度
 */
void put_bytes(const uint8_t *data, size_t len)
{
    console_write(data, len);
}

/**
 * @brief 获取一个输入字符
 *
 * @return int 读取到的字符，无数据时返回-1
 */
int getc(void)
{
    return console_getc();
}

/**
 * @brief 打印内核信息
 *
 * @param fmt 格式化字符串
 * @param ... 可变参数
 */
void printk(const char *fmt, ...)
{
    va_list args;
    umword_t state = 0;
    thread_t *cut_th = thread_get_current();
    int prefix_len;

    state = spinlock_lock(&lock);

    /* 格式化线程名前缀: [thread_name]: */
    xsprintf(print_cache, "[%8s]: ",
             kobject_get_name(&cut_th->kobj));
    prefix_len = strlen(print_cache);

    /* 格式化用户消息 */
    va_start(args, fmt);
    xvsprintf(print_cache + prefix_len, fmt, args);
    va_end(args);

    /* 通过控制台输出（控制台自动附加时间戳前缀） */
    console_write((const uint8_t *)print_cache, strlen(print_cache));

    spinlock_set(&lock, state);
}

/**
 * @brief 打印内核信息并换行
 *
 * @param fmt 格式化字符串
 * @param ... 可变参数
 */
void printkln(const char *fmt, ...)
{
    va_list args;
    umword_t state = 0;
    thread_t *cut_th = thread_get_current();
    int prefix_len;
    int msg_len;

    state = spinlock_lock(&lock);

    /* 格式化线程名前缀: [thread_name]: */
    xsprintf(print_cache, "[%8s]: ",
             kobject_get_name(&cut_th->kobj));
    prefix_len = strlen(print_cache);

    /* 格式化用户消息 */
    va_start(args, fmt);
    xvsprintf(print_cache + prefix_len, fmt, args);
    va_end(args);

    /* 追加 \r\n */
    msg_len = strlen(print_cache);
    print_cache[msg_len] = '\r';
    print_cache[msg_len + 1] = '\n';
    print_cache[msg_len + 2] = '\0';

    /* 通过控制台输出（控制台自动附加时间戳前缀） */
    console_write((const uint8_t *)print_cache, strlen(print_cache));

    spinlock_set(&lock, state);
}
