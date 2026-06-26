/**
 * @file klog.h
 * @brief 用户态内核日志宏 — 简化日志写入
 *
 * 使用方式:
 *   #include <klog.h>
 *   KLOG_I("app started, version=%d", 1);
 *   KLOG_TAG_E("MQTT", "connection failed: %s", err);
 *
 * 依赖:
 *   - unistd.h (提供 klog_write 系统调用封装)
 */

#pragma once

#include <unistd.h>

/* ================================================================
 * 日志级别常量 (与内核 klog.h 中的 enum klog_level 保持一致)
 * ================================================================ */

#define KLOG_LVL_ERROR   1
#define KLOG_LVL_WARNING 2
#define KLOG_LVL_INFO    3
#define KLOG_LVL_DEBUG   4
#define KLOG_LVL_VERBOSE 5

/* ================================================================
 * 便捷宏 — 自动使用当前源文件名作为 tag
 * ================================================================ */

/** 错误日志 */
#define KLOG_E(fmt, ...) \
    klog_write(KLOG_LVL_ERROR, __FILE__, fmt, ##__VA_ARGS__)

/** 警告日志 */
#define KLOG_W(fmt, ...) \
    klog_write(KLOG_LVL_WARNING, __FILE__, fmt, ##__VA_ARGS__)

/** 信息日志 */
#define KLOG_I(fmt, ...) \
    klog_write(KLOG_LVL_INFO, __FILE__, fmt, ##__VA_ARGS__)

/** 调试日志 */
#define KLOG_D(fmt, ...) \
    klog_write(KLOG_LVL_DEBUG, __FILE__, fmt, ##__VA_ARGS__)

/** 冗余日志 */
#define KLOG_V(fmt, ...) \
    klog_write(KLOG_LVL_VERBOSE, __FILE__, fmt, ##__VA_ARGS__)

/* ================================================================
 * 带自定义 tag 的宏 — 允许指定模块标识
 * ================================================================ */

#define KLOG_TAG_E(tag, fmt, ...) \
    klog_write(KLOG_LVL_ERROR, tag, fmt, ##__VA_ARGS__)

#define KLOG_TAG_W(tag, fmt, ...) \
    klog_write(KLOG_LVL_WARNING, tag, fmt, ##__VA_ARGS__)

#define KLOG_TAG_I(tag, fmt, ...) \
    klog_write(KLOG_LVL_INFO, tag, fmt, ##__VA_ARGS__)

#define KLOG_TAG_D(tag, fmt, ...) \
    klog_write(KLOG_LVL_DEBUG, tag, fmt, ##__VA_ARGS__)
