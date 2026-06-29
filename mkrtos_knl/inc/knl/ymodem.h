/**
 * @file ymodem.h
 * @brief Ymodem 文件传输协议 — 状态机轮转式实现
 *
 * 基于 chxaitz/Ymodem-rotate-state-machine 移植，
 * 采用非死循环的状态机轮转设计，通过 mk_ymodem_rx_put/mk_ymodem_tx_put 驱动。
 * 底层 I/O 通过 console_raw API 实现，文件操作通过 VFS 回调实现。
 *
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 * MIT License (compatible with original)
 */
#pragma once

#include <types.h>
#include <chardev.h>

/* ================================================================
 * Ymodem 协议常量
 * ================================================================ */

/** @brief 128 字节数据包标识 */
#define SOH (0x01)
/** @brief 1024 字节数据包标识 */
#define STX (0x02)
/** @brief 传输结束 */
#define EOT (0x04)
/** @brief 确认应答 */
#define ACK (0x06)
/** @brief 否定应答（请求重传） */
#define NAK (0x15)
/** @brief 取消传输 */
#define CAN (0x18)
/** @brief 字符 'C'（接收方发起传输请求） */
#define CNC (0x43)

/** @brief 包序号在包中的偏移 */
#define PACKET_SEQNO_INDEX      (1)
/** @brief 包序号补码在包中的偏移 */
#define PACKET_SEQNO_COMP_INDEX (2)
/** @brief 包头大小: SOH/STX + seq + ~seq */
#define PACKET_HEADER           (3)
/** @brief 包尾大小: CRC16 两字节 */
#define PACKET_TRAILER          (2)
/** @brief 包开销: header + trailer */
#define PACKET_OVERHEAD         (PACKET_HEADER + PACKET_TRAILER)
/** @brief 128 字节数据包大小 */
#define PACKET_SIZE             (128)
/** @brief 1024 字节数据包大小 */
#define PACKET_1K_SIZE          (1024)

#if IS_ENABLED(CONFIG_YMODEM_1K_PACKET)
/** @brief 实际使用的最大数据包大小 */
#define YMODEM_DATA_MAX_SIZE    PACKET_1K_SIZE
#else
#define YMODEM_DATA_MAX_SIZE    PACKET_SIZE
#endif
/** @brief 最大协议包大小 (数据 + 包头包尾) */
#define YMODEM_MAX_PACKET       (YMODEM_DATA_MAX_SIZE + PACKET_OVERHEAD)

/** @brief 文件名最大长度（含结尾 '\0'） */
#define YMODEM_FILE_NAME_LENGTH (64)
/** @brief 文件大小字符串最大长度（含结尾 '\0'） */
#define YMODEM_FILE_SIZE_LENGTH (16)

/** @brief 最大连续错误次数 */
#define YMODEM_MAX_ERRORS       (5)
/** @brief 默认超时时间 (ms) */
#define YMODEM_TIMEOUT_MS       (3000)

/* ================================================================
 * 返回值
 * ================================================================ */

/** @brief 操作成功 */
#define YMODEM_OK               (0)
/** @brief 操作失败 */
#define YMODEM_ERR              (1)
/** @brief 空包（仅用于内部状态机） */
#define YMODEM_PAC_EMPTY        (3)

/* ================================================================
 * 状态枚举
 * ================================================================ */

/** @brief 接收状态 */
typedef enum ymodem_rx_state
{
    YMODEM_RX_IDLE = 0,  /**< 空闲 */
    YMODEM_RX_ACK  = 1,  /**< 等待数据包 */
    YMODEM_RX_EOT  = 2,  /**< 等待结束确认 */
    YMODEM_RX_ERR  = 3,  /**< 错误 */
    YMODEM_RX_EXIT = 4,  /**< 退出 */
} mk_ymodem_rx_state_t;

/** @brief 发送状态 */
typedef enum ymodem_tx_state
{
    YMODEM_TX_IDLE     = 0,  /**< 空闲 */
    YMODEM_TX_IDLE_ACK = 1,  /**< 等待 C 或 ACK */
    YMODEM_TX_DATA     = 2,  /**< 发送数据中 */
    YMODEM_TX_DATA_ACK = 3,  /**< 等待数据包 ACK */
    YMODEM_TX_EOT      = 4,  /**< 等待 EOT 确认 */
    YMODEM_TX_ERR      = 5,  /**< 错误 */
    YMODEM_TX_EXIT     = 6,  /**< 退出 */
} mk_ymodem_tx_state_t;

/* ================================================================
 * 用户回调类型
 * ================================================================ */

/**
 * @brief 接收文件头回调
 *
 * 当收到文件信息包时调用，用户应在此创建/打开文件。
 *
 * @param fil_nm 文件名 (以 '\0' 结尾)
 * @param fil_sz 文件大小
 * @return YMODEM_OK 成功，YMODEM_ERR 失败
 */
typedef int (*ymodem_rx_header_fn)(const char *fil_nm, size_t fil_sz);

/**
 * @brief 接收数据块回调
 *
 * 将收到的数据写入文件。
 *
 * @param buf    数据缓冲区
 * @param offset 文件写入偏移量
 * @param size   数据大小
 * @return YMODEM_OK 成功，YMODEM_ERR 失败
 */
typedef int (*ymodem_rx_pac_get_fn)(const char *buf, size_t offset, size_t size);

/**
 * @brief 接收完成回调
 *
 * 传输结束（成功或失败）时调用，用户应关闭文件。
 *
 * @param status YMODEM_OK / YMODEM_ERR
 * @return YMODEM_OK
 */
typedef int (*ymodem_rx_finish_fn)(int status);

/**
 * @brief 发送文件头回调
 *
 * 当接收方请求发送时调用，用户应打开文件并返回文件名和大小。
 *
 * @param fil_nm [out] 文件名 (以 '\0' 结尾)
 * @param fil_sz [out] 文件大小
 * @return YMODEM_OK 成功，YMODEM_ERR 失败（将发送空包）
 */
typedef int (*ymodem_tx_header_fn)(char **fil_nm, size_t *fil_sz);

/**
 * @brief 发送数据块回调
 *
 * 从文件中读取数据用于发送。
 *
 * @param buf    数据缓冲区
 * @param offset 文件读取偏移量
 * @param size   期望读取大小
 * @return YMODEM_OK 成功，YMODEM_ERR 失败
 */
typedef int (*ymodem_tx_pac_get_fn)(char *buf, size_t offset, size_t size);

/**
 * @brief 发送完成回调
 *
 * 传输结束（成功或失败）时调用，用户应关闭文件并释放资源。
 *
 * @param status YMODEM_OK / YMODEM_ERR
 * @return YMODEM_OK
 */
typedef int (*ymodem_tx_finish_fn)(int status);

/* ================================================================
 * 回调注册
 * ================================================================ */

/**
 * @brief 设置接收回调
 *
 * @param header 文件头回调
 * @param pac    数据块回调
 * @param finish 完成回调
 */
void mk_ymodem_set_rx_callbacks(ymodem_rx_header_fn header,
                              ymodem_rx_pac_get_fn pac,
                              ymodem_rx_finish_fn finish);

/**
 * @brief 设置发送回调
 *
 * @param header 文件头回调
 * @param pac    数据块回调
 * @param finish 完成回调
 */
void mk_ymodem_set_tx_callbacks(ymodem_tx_header_fn header,
                              ymodem_tx_pac_get_fn pac,
                              ymodem_tx_finish_fn finish);

/**
 * @brief 设置发送文件名（发送前由用户调用）
 *
 * @param fil_nm 文件名
 * @return YMODEM_OK 成功
 */
int mk_ymodem_tx_set_file(const char *fil_nm);

/**
 * @brief 设置接收文件存放路径（接收前由用户调用）
 *
 * @param path 目录路径
 */
void mk_ymodem_set_rx_path(const char *path);

/* ================================================================
 * 状态机驱动 API
 * ================================================================ */

/**
 * @brief Ymodem 接收状态机入口
 *
 * 每收到一个完整协议包时调用一次。
 *
 * @param buf   包数据缓冲区
 * @param rx_sz 包大小，0 表示超时
 */
void mk_ymodem_rx_put(char *buf, size_t rx_sz);

/**
 * @brief Ymodem 发送状态机入口
 *
 * 每收到一个完整协议包时调用一次。
 *
 * @param buf   包数据缓冲区
 * @param rx_sz 包大小，0 表示超时
 */
void mk_ymodem_tx_put(char *buf, size_t rx_sz);

/**
 * @brief 获取当前接收状态
 */
mk_ymodem_rx_state_t mk_ymodem_rx_get_state(void);

/**
 * @brief 获取当前发送状态
 */
mk_ymodem_tx_state_t mk_ymodem_tx_get_state(void);

/**
 * @brief 重置状态机到 IDLE
 */
void mk_ymodem_reset(void);

/* ================================================================
 * 传输循环 API（高层封装）
 * ================================================================ */

/**
 * @brief 从 UART 读取一个完整的 Ymodem 协议包
 *
 * 基于首字节判断包类型:
 *   - SOH: 读取完整 133 字节包 (3 header + 128 data + 2 CRC)
 *   - STX: 读取完整 1029 字节包 (3 header + 1024 data + 2 CRC)
 *   - 控制字符 (EOT/ACK/NAK/CAN/CNC): 返回 1 字节
 *
 * @param uart       字符设备
 * @param buf        输出缓冲区 (至少 YMODEM_MAX_PACKET 字节)
 * @param size       缓冲区大小
 * @param timeout_ms 首字节超时 (ms)，0=永久等待
 * @return int 实际读取字节数，0=超时，负值=错误
 */
int mk_ymodem_read_packet(mk_chardev_t *uart, char *buf, size_t size, int timeout_ms);

/**
 * @brief 执行 Ymodem 接收流程
 *
 * 完整的接收协议循环: 等待并处理所有数据包直到传输结束。
 * 使用注册的 rx callbacks 进行文件操作。
 *
 * @param uart 字符设备
 * @return YMODEM_OK 成功，YMODEM_ERR 失败
 */
int mk_ymodem_run_rx(mk_chardev_t *uart);

/**
 * @brief 执行 Ymodem 发送流程
 *
 * 完整的发送协议循环: 等待接收方请求并发送所有数据包。
 * 使用注册的 tx callbacks 进行文件操作。
 * 调用前需要先通过 mk_ymodem_tx_set_file() 设置要发送的文件。
 *
 * @param uart 字符设备
 * @return YMODEM_OK 成功，YMODEM_ERR 失败
 */
int mk_ymodem_run_tx(mk_chardev_t *uart);

/* ================================================================
 * 测试钩子（仅 CONFIG_KNL_TEST 时可用）
 * ================================================================ */

#if IS_ENABLED(CONFIG_KNL_TEST)

/**
 * @brief 设置测试模式的输出捕获回调
 *
 * 替换 __putchar/__putbuf 的默认行为（mk_console_putc_raw），
 * 改为调用测试提供的回调函数，便于验证状态机输出。
 *
 * @param putc_fn  单字符输出回调（NULL 恢复默认）
 * @param putbuf_fn 批量输出回调（NULL 恢复默认）
 */
void ymodem_test_hook_output(void (*putc_fn)(char),
                              void (*putbuf_fn)(char *, size_t));

/**
 * @brief 获取测试捕获的输出缓冲区内容
 *
 * @param buf [out] 输出缓冲区
 * @param len [out] 已捕获的字节数
 */
void ymodem_test_get_capture(char *buf, size_t *len);

/**
 * @brief 清空测试捕获缓冲区
 */
void mk_ymodem_test_clear_capture(void);

/**
 * @brief 公开内部 CRC16 计算函数供测试
 */
uint16_t ymodem_test_crc16(const uint8_t *buf, size_t count);

/**
 * @brief 公开包检查函数供测试
 */
uint8_t ymodem_test_pac_check(char *buf, size_t sz);

#endif /* CONFIG_KNL_TEST */
