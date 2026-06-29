/**
 * @file console.h
 * @author ATShining (1358745329@qq.com)
 * @brief 控制台驱动 - 封装字符设备，提供带时间戳的输出
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>

/**
 * @brief 输出单个字符到控制台
 *
 * @param c 字符
 */
void mk_console_putc(int c);

/**
 * @brief 向控制台写数据（自动附加时间戳前缀）
 *
 * @param data 数据缓冲区
 * @param len 数据长度
 */
void mk_console_write(const uint8_t *data, size_t len);

/**
 * @brief 从控制台读取一个字符
 *
 * @return int 读取到的字符，无数据时返回-1
 */
int mk_console_getc(void);

/* ================================================================
 * Console 多路复用 - 用于协议传输（如 Ymodem）独占 UART
 * ================================================================ */

/**
 * @brief 挂起控制台输出
 *
 * 调用后 mk_console_putc/mk_console_write 静默返回，mk_printk 输出被抑制。
 * mk_console_getc 也返回 -1。用于协议传输期间避免日志干扰。
 */
void mk_console_suspend(void);

/**
 * @brief 恢复控制台输出
 *
 * 恢复正常的 console 输入输出。
 */
void mk_console_resume(void);

/**
 * @brief 查询控制台是否挂起
 *
 * @return 1 已挂起，0 正常
 */
int mk_console_is_suspended(void);

/**
 * @brief 从 UART 直接读取（绕过 console 层）
 *
 * 无视 suspended 状态，直接从 console 关联的 chardev 读取。
 *
 * @param buf 数据缓冲区
 * @param len 期望读取长度
 * @param flags 打开标志（0=阻塞，O_NONBLOCK=非阻塞）
 * @return int 实际读取字节数，负值表示错误
 */
int mk_console_read_raw(uint8_t *buf, size_t len, int flags);

/**
 * @brief 向 UART 直接输出（无时间戳，无 spinlock）
 *
 * 用于协议传输时输出原始字节到串口，不附加时间戳前缀。
 * 无视 suspended 状态。
 *
 * @param c 字符
 */
void mk_console_putc_raw(int c);

/**
 * @brief 向 UART 批量直接输出（无时间戳，无 spinlock）
 *
 * @param data 数据缓冲区
 * @param len 数据长度
 */
void mk_console_write_raw(const uint8_t *data, size_t len);
