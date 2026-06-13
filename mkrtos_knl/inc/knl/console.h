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
void console_putc(int c);

/**
 * @brief 向控制台写数据（自动附加时间戳前缀）
 *
 * @param data 数据缓冲区
 * @param len 数据长度
 */
void console_write(const uint8_t *data, size_t len);

/**
 * @brief 从控制台读取一个字符
 *
 * @return int 读取到的字符，无数据时返回-1
 */
int console_getc(void);
