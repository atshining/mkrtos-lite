/**
 * @file mk_printk.h
 * @author zhagnzheng (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-14
 *
 * @copyright Copyright (c) 2023
 *
 */
#pragma once

#include <kobject.h>
#include <types.h>
#include <arch.h>
/**
 * @brief 向io输出一个字符
 *
 * @param c
 */
void mk_putc(int c);
/**
 * @brief 获取io的一个输入
 *
 * @return int
 */
int mk_getc(void);
void mk_put_bytes(const uint8_t *data, size_t len);
/**
 * @brief 打印内核信息
 *
 * @param fmt
 * @param ...
 */
void mk_printk(const char *fmt, ...);
void mk_printkln(const char *fmt, ...);

/**
 * @brief 直接控制台输出（绕过 klog，无阻塞）
 *
 * 仅输出到 console，不写入 klog ring buffer。用于持有可能被
 * klog flush 线程依赖的锁（如 mem_chain）的临界区调试输出。
 * 该函数内部仅持有 printk spinlock，不会阻塞等待任何线程。
 *
 * @note 非调试场景应使用 mk_printk()，保留日志持久化能力。
 */
void mk_printk_direct(const char *fmt, ...);

void dumpstack(void);

/**
 * @brief 可变参数宏
 *
 */
#define MK_DBG_PRINT_KOBJ(kobj, fmt, ...) mk_printk(mk_kobject_get_name(kobj), "[%s]" fmt, __VA_ARGS__)
#define MK_DBG_PRINTK(fmt, ...) mk_printk("[%d]" fmt, mk_sys_tick_cnt_get(), __VA_ARGS__)