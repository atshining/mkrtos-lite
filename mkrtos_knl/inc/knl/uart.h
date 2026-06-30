/**
 * @file uart.h
 * @author ATShining (1358745329@qq.com)
 * @brief UART 驱动接口 - ioctl 命令定义
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#pragma once

#include <types.h>

/* ================================================================
 * UART 配置结构体
 * ================================================================ */

/**
 * @brief UART 配置参数
 */
typedef struct mk_uart_config
{
    uint32_t baudrate;   //!< 波特率 (如 115200)
    uint16_t word_len;   //!< 数据位 (USART_WordLength_8b / _9b)
    uint16_t stop_bits;  //!< 停止位 (USART_StopBits_1 / _0_5 / _2 / _1_5)
    uint16_t parity;     //!< 校验位 (USART_Parity_No / _Even / _Odd)
    uint16_t flow_ctrl;  //!< 流控 (USART_HardwareFlowControl_None / _RTS / _CTS / _RTS_CTS)
} mk_uart_config_t;

/**
 * @brief UART 缓冲区信息
 */
typedef struct mk_uart_buf_info
{
    int rx_count;  //!< 接收缓冲区中可用字节数
    int rx_size;   //!< 接收缓冲区总大小
} mk_uart_buf_info_t;

/* ================================================================
 * UART ioctl 命令
 * ================================================================ */

/**
 * @brief 设置波特率
 * @arg uint32_t* 目标波特率
 */
#define MK_UART_IOC_SET_BAUDRATE 0x01

/**
 * @brief 获取当前波特率
 * @arg uint32_t* 当前波特率输出
 */
#define MK_UART_IOC_GET_BAUDRATE 0x02

/**
 * @brief 设置完整 UART 配置
 * @arg const mk_uart_config_t* 新配置
 */
#define MK_UART_IOC_SET_CONFIG 0x03

/**
 * @brief 获取当前 UART 配置
 * @arg mk_uart_config_t* 当前配置输出
 */
#define MK_UART_IOC_GET_CONFIG 0x04

/**
 * @brief 获取接收缓冲区信息
 * @arg mk_uart_buf_info_t* 缓冲区信息输出
 */
#define MK_UART_IOC_GET_BUF_INFO 0x10

/**
 * @brief 清空接收缓冲区
 * @arg NULL
 */
#define MK_UART_IOC_FLUSH_RX 0x11

/**
 * @brief 设置 TX 模式（需 CONFIG_UART_INTERRUPT_TX）
 * @arg const int* 0=轮询模式(busy-wait), 1=中断模式(ISR驱动)
 */
#define MK_UART_IOC_SET_TX_MODE 0x20

/**
 * @brief 获取 TX 模式
 * @arg int* 输出：0=轮询, 1=中断
 */
#define MK_UART_IOC_GET_TX_MODE 0x21

/* ================================================================
 * UART 引脚描述（供驱动内部使用）
 * ================================================================ */

/**
 * @brief 单个 UART 引脚的 GPIO 子系统配置描述
 */
typedef struct mk_uart_pin_desc
{
    uint8_t chip_id;  /**< GPIO 芯片编号 (0=GPIOA, 1=GPIOB, ...) */
    uint8_t pin;      /**< 引脚编号 (0-15) */
    uint8_t af;       /**< 复用功能编号 (GPIO_AF_USARTx = 0x07) */
} mk_uart_pin_desc_t;
