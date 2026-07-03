/**
 * @file bm_fw.h
 * @brief 基准测试框架 — 高精度计时、64位整数打印、格式化输出 (header-only)
 *
 * 使用 CLOCK_MONOTONIC 进行高精度纳秒计时。
 * 测量前自动预热 (WARMUP_ITERS 次) 消除首次 syscall/cache 冷启动开销。
 *
 * 注意: 用户态 printf (移植自 ChaN xprintf) 仅支持 %l (32-bit long)，
 * 不支持 %ll (64-bit long long)。本框架通过 bm_ll_to_str() 将 64 位值
 * 转为十进制字符串后使用 %s 打印。
 */

#pragma once

#include <stdio.h>
#include <time.h>

/* ================================================================
 * 常量
 * ================================================================ */

/** 预热迭代次数 — 测量前不记时执行 */
#define BM_WARMUP_ITERS  100

/* ================================================================
 * 64 位整数 → 字符串转换 (printf 不支持 %lld 的替代方案)
 * ================================================================ */

/**
 * @brief 将 unsigned long long 转为十进制字符串
 *
 * @param val   要转换的值
 * @param buf   输出缓冲区
 * @param bufsz 缓冲区大小 (建议 >= 24)
 * @return 写入的字符数 (不含 '\0')
 */
static inline int bm_ull_to_str(unsigned long long val, char *buf, int bufsz)
{
    char tmp[24];  /* 2^64 ≈ 1.8e19 → 最多 20 位十进制 */
    int i = 0;

    if (val == 0)
    {
        tmp[i++] = '0';
    }
    else
    {
        while (val > 0 && i < (int)sizeof(tmp))
        {
            tmp[i++] = (char)('0' + (val % 10));
            val /= 10;
        }
    }

    /* 反转到输出缓冲区 */
    int j = 0;
    while (i > 0 && j < bufsz - 1)
        buf[j++] = tmp[--i];
    buf[j] = '\0';
    return j;
}

/**
 * @brief 将 long long (有符号) 转为十进制字符串
 */
static inline int bm_ll_to_str(long long val, char *buf, int bufsz)
{
    if (val < 0)
    {
        buf[0] = '-';
        return 1 + bm_ull_to_str((unsigned long long)(-val),
                                  buf + 1, bufsz - 1);
    }
    return bm_ull_to_str((unsigned long long)val, buf, bufsz);
}

/* ================================================================
 * 计时工具
 * ================================================================ */

/**
 * @brief 获取当前单调时钟纳秒值
 */
static inline long long bm_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/**
 * @brief 计算两个 timespec 之间的纳秒差 (end - start)
 */
static inline long long bm_elapsed_ns(const struct timespec *start,
                                       const struct timespec *end)
{
    long long s = (long long)start->tv_sec * 1000000000LL + start->tv_nsec;
    long long e = (long long)end->tv_sec   * 1000000000LL + end->tv_nsec;
    return e - s;
}

/* ================================================================
 * 结果结构体
 * ================================================================ */

/** 延迟/耗时测试结果 */
typedef struct {
    const char *name;       /**< 测试名称 */
    long long   total_ns;   /**< 总耗时 (纳秒) */
    int         iterations; /**< 迭代次数 */
} bm_latency_result_t;

/** 吞吐量测试结果 */
typedef struct {
    const char *name;       /**< 测试名称 */
    int         block_size; /**< 块大小 (字节), 0 表示不适用 */
    long long   total_bytes;/**< 总数据量 */
    long long   elapsed_ns; /**< 耗时 (纳秒) */
} bm_throughput_result_t;

/* ================================================================
 * 格式化输出 (全部使用 %s 打印 64 位值，避免 %lld 不支持)
 * ================================================================ */

/**
 * @brief 打印分隔标题
 */
static inline void bm_print_sep(const char *title)
{
    printf("\n========================================\n");
    printf("  %s\n", title);
    printf("========================================\n");
}

/**
 * @brief 打印延迟测试结果行
 *
 * 输出: name | avg_ns ns/call | iters
 */
static inline void bm_print_latency(const char *name, long long total_ns,
                                     int iters)
{
    long long avg = total_ns / iters;
    char avg_buf[24];
    bm_ll_to_str(avg, avg_buf, sizeof(avg_buf));
    printf("  %-36s %6s ns/call  (%d iters)\n", name, avg_buf, iters);
}

/**
 * @brief 打印吞吐量测试结果行
 *
 * 输出: name | blk=%d | KB/s | total_bytes
 */
static inline void bm_print_throughput(const char *name, int block_size,
                                        long long total_bytes,
                                        long long elapsed_ns)
{
    /* 计算 KB/s：bytes * 1e9 / ns / 1024 */
    long long kbps;
    if (elapsed_ns > 0)
        kbps = total_bytes * 1000000000LL / elapsed_ns / 1024;
    else
        kbps = 0;

    char kbps_buf[24], bytes_buf[24];
    bm_ll_to_str(kbps, kbps_buf, sizeof(kbps_buf));
    bm_ll_to_str(total_bytes, bytes_buf, sizeof(bytes_buf));

    if (block_size > 0)
        printf("  %-28s blk=%4d  %6s KB/s  (%s bytes)\n",
               name, block_size, kbps_buf, bytes_buf);
    else
        printf("  %-28s         %6s KB/s  (%s bytes)\n",
               name, kbps_buf, bytes_buf);
}

/**
 * @brief 打印速率测试结果 (ops/s)
 */
static inline void bm_print_rate(const char *name, long long count,
                                  long long elapsed_ns)
{
    long long rate;
    if (elapsed_ns > 0)
        rate = count * 1000000000LL / elapsed_ns;
    else
        rate = 0;

    char rate_buf[24], count_buf[24];
    bm_ll_to_str(rate, rate_buf, sizeof(rate_buf));
    bm_ll_to_str(count, count_buf, sizeof(count_buf));

    printf("  %-36s %6s ops/s  (%s ops)\n", name, rate_buf, count_buf);
}
