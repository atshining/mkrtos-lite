/**
 * @file klog.h
 * @author ATShining (1358745329@qq.com)
 * @brief 内核日志子系统 (klog) — 异步、分级、持久化的日志框架
 * @version 0.1
 * @date 2026-06-25
 *
 * @copyright Copyright (c) 2026
 *
 * 设计理念（遵循 EasyLogger 的思想）:
 *  - 异步非阻塞：日志写入环形缓冲区后立即返回，由 workqueue 后台刷入文件
 *  - 级别过滤：支持 NONE/ERROR/WARNING/INFO/DEBUG/VERBOSE 6 级
 *  - 标签支持：每条日志带 tag（如 "PRINTK", "USER", "APP_MQTT"）
 *  - 文件循环：日志存储在 SPI Flash 上，按大小切分 + 循环滚动
 *  - ISR 安全：mk_klog_write 使用 spinlock 保护，可在中断上下文调用
 */

#pragma once

#include <types.h>

/* ================================================================
 * 日志级别 (对齐 EasyLogger LogLevel 语义)
 * ================================================================ */

enum mk_klog_level {
    MK_KLOG_NONE    = 0,   /**< 关闭所有日志输出 */
    MK_KLOG_ERROR   = 1,   /**< 错误 */
    MK_KLOG_WARNING = 2,   /**< 警告 */
    MK_KLOG_INFO    = 3,   /**< 信息 */
    MK_KLOG_DEBUG   = 4,   /**< 调试 */
    MK_KLOG_VERBOSE = 5,   /**< 冗余（最详细） */
};

/** 将日志级别转为可读字符串 */
static inline const char *klog_level_str(int level)
{
    static const char * const names[] = {
        "NONE", "ERROR", "WARN", "INFO", "DEBUG", "VERBOSE"
    };
    if (level < 0 || level > 5) return "?";
    return names[level];
}

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 写入一条日志
 *
 * @param level  日志级别（MK_KLOG_ERROR..MK_KLOG_VERBOSE）
 * @param tag    标签，最长 16 字符（如 "PRINTK", "USER", "APP"）
 * @param fmt    格式化字符串
 * @param ...    可变参数
 *
 * @note 线程上下文：若 ring buffer 满则阻塞等待 flush 释放空间（最多 500ms），
 *       超时后丢弃最旧行兜底。ISR 上下文：满时直接丢弃最旧行（无法阻塞调度）。
 *       消息长度超过 KLOG_LINE_MAX 时自动截断。
 */
void mk_klog_write(int level, const char *tag, const char *fmt, ...);

/**
 * @brief 设置全局日志级别过滤
 * @param level 新级别（MK_KLOG_NONE = 关闭所有文件输出）
 */
void mk_klog_set_level(int level);

/**
 * @brief 获取当前全局日志级别
 * @return 当前级别 (0-5)
 */
int mk_klog_get_level(void);

/**
 * @brief 强制刷新环形缓冲区到文件（同步等待）
 *
 * 通常在关机、重启或测试前调用，确保所有缓冲日志落盘。
 */
void mk_klog_flush(void);

/**
 * @brief 初始化 klog 子系统（由 MK_INIT_STAGE2 自动调用）
 *
 * 内部操作:
 *  1. 创建 /klog 目录
 *  2. 分配环形缓冲区
 *  3. 打开 /klog/klog.0
 *  4. 初始化 flush workqueue
 */
void mk_klog_init(void);

/* ================================================================
 * Shell 命令回调（供 klog_cmd.c 使用）
 * ================================================================ */

/**
 * @brief 获取日志统计信息
 *
 * @param buf   输出缓冲区
 * @param size  缓冲区大小
 * @return 实际写入字节数（含 '\0'）
 */
int mk_klog_get_stats(char *buf, size_t size);

/**
 * @brief 读取最近 N 行日志
 *
 * @param buf   输出缓冲区
 * @param size  缓冲区大小
 * @param lines 期望读取的行数
 * @return 实际写入字节数（含 '\0'），0 表示无日志
 */
int mk_klog_read_logs(char *buf, size_t size, int lines);

/**
 * @brief 清空所有日志文件
 * @return 0 成功，<0 错误码
 */
int mk_klog_clear(void);

/**
 * @brief 导出全部日志（回调方式，适用于全部日志导出）
 *
 * @param cb     回调函数，每次接收到一个以 '\0' 结尾的日志数据块
 * @param user   用户数据，透传给回调
 * @return 总导出字节数，0 表示无日志
 *
 * @note 与 mk_klog_read_logs 不同，此函数遍历所有日志文件，逐块调用回调，
 *       适合 dump 全部日志到 shell 输出等场景，不受单次缓冲区大小限制。
 */
typedef void (*mk_klog_dump_cb_t)(const char *data, void *user);
int mk_klog_dump_all(mk_klog_dump_cb_t cb, void *user);

/**
 * @brief 检查 klog 子系统是否已就绪
 * @return TRUE 表示已初始化完成，可安全写入
 */
bool_t mk_klog_is_ready(void);

void mk_klog_set_drop_when_full(bool_t drop);

