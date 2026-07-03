/**
 * @file bm_fs.c
 * @brief 文件系统基准测试 — 读写吞吐量、文件创建/删除速率、目录操作速率
 *
 * 基于 ramfs (挂载在 /) 进行测试。
 * 每个测试自清理，临时文件使用 /bm_fs_xxx 前缀。
 * 总测试数据量: 4096 字节/块大小测试。
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <time.h>

#include "bm_fw.h"

#define TOTAL_BYTES    4096
#define CREATE_COUNT   32
#define DIR_COUNT      32

static const int g_block_sizes[] = { 16, 64, 256, 1024 };
static const int g_block_count  = sizeof(g_block_sizes) / sizeof(g_block_sizes[0]);

/* ---- 临时文件路径 ---- */
#define TFILE      "/bm_fs_test.dat"
#define TFILE_FMT  "/bm_fs_%d"
#define TDIR_FMT   "/bm_dir_%d"

/* ================================================================
 * 辅助: 清理文件
 * ================================================================ */

static void fs_cleanup(void)
{
    unlink(TFILE);
    for (int i = 0; i < CREATE_COUNT; i++)
    {
        char name[32];
        (void)snprintf(name, sizeof(name), TFILE_FMT, i);
        unlink(name);
    }
    for (int i = 0; i < DIR_COUNT; i++)
    {
        char name[32];
        (void)snprintf(name, sizeof(name), TDIR_FMT, i);
        rmdir(name);
    }
}

/* ================================================================
 * 1. 顺序写吞吐
 * ================================================================ */

static void bm_fs_write(void)
{
    bm_print_sep("FS: Sequential Write Throughput (ramfs)");

    for (int s = 0; s < g_block_count; s++)
    {
        int blk = g_block_sizes[s];
        char *buf = malloc(blk);
        if (!buf)
        {
            printf("  [SKIP] malloc(%d) failed\n", blk);
            continue;
        }
        memset(buf, 0xAB, blk);

        int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
        if (fd < 0)
        {
            printf("  [SKIP] open failed, errno=%d\n", errno);
            free(buf);
            continue;
        }

        int loops = TOTAL_BYTES / blk;

        /* 预热 */
        for (int i = 0; i < 10; i++)
        {
            lseek(fd, 0, SEEK_SET);
            for (int j = 0; j < loops; j++)
                write(fd, buf, blk);
        }

        /* 正式测量 */
        lseek(fd, 0, SEEK_SET);
        long long t0 = bm_now_ns();
        for (int i = 0; i < loops; i++)
            write(fd, buf, blk);
        long long t1 = bm_now_ns();

        close(fd);

        char label[48];
        (void)snprintf(label, sizeof(label), "Write throughput (blk=%d)", blk);
        bm_print_throughput(label, blk, TOTAL_BYTES, t1 - t0);

        free(buf);
        unlink(TFILE);
        usleep(20000);
    }
}

/* ================================================================
 * 2. 顺序读吞吐
 * ================================================================ */

static void bm_fs_read(void)
{
    bm_print_sep("FS: Sequential Read Throughput (ramfs)");

    for (int s = 0; s < g_block_count; s++)
    {
        int blk = g_block_sizes[s];

        /* 预创建文件 */
        {
            int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
            if (fd < 0) { printf("  [SKIP] open failed\n"); continue; }
            char *wbuf = malloc(TOTAL_BYTES);
            if (wbuf)
            {
                memset(wbuf, 0xCD, TOTAL_BYTES);
                write(fd, wbuf, TOTAL_BYTES);
                free(wbuf);
            }
            close(fd);
        }

        char *buf = malloc(blk);
        if (!buf)
        {
            printf("  [SKIP] malloc(%d) failed\n", blk);
            unlink(TFILE);
            continue;
        }

        int fd = open(TFILE, O_RDONLY);
        if (fd < 0)
        {
            printf("  [SKIP] open O_RDONLY failed, errno=%d\n", errno);
            free(buf);
            unlink(TFILE);
            continue;
        }

        int loops = TOTAL_BYTES / blk;

        /* 预热 */
        for (int i = 0; i < 10; i++)
        {
            lseek(fd, 0, SEEK_SET);
            for (int j = 0; j < loops; j++)
                read(fd, buf, blk);
        }

        /* 正式测量 */
        lseek(fd, 0, SEEK_SET);
        long long t0 = bm_now_ns();
        for (int i = 0; i < loops; i++)
            read(fd, buf, blk);
        long long t1 = bm_now_ns();

        close(fd);

        char label[48];
        (void)snprintf(label, sizeof(label), "Read throughput (blk=%d)", blk);
        bm_print_throughput(label, blk, TOTAL_BYTES, t1 - t0);

        free(buf);
        unlink(TFILE);
        usleep(20000);
    }
}

/* ================================================================
 * 3. 文件创建/删除速率
 * ================================================================ */

static void bm_fs_create(void)
{
    bm_print_sep("FS: File Create/Delete Rate");

    int n = CREATE_COUNT;

    /* ---- 创建速率 ---- */
    {
        long long t0 = bm_now_ns();
        for (int i = 0; i < n; i++)
        {
            char name[32];
            (void)snprintf(name, sizeof(name), TFILE_FMT, i);
            int fd = open(name, O_RDWR | O_CREAT | O_TRUNC);
            if (fd >= 0) close(fd);
        }
        long long t1 = bm_now_ns();
        bm_print_rate("File creation (open+close)", n, t1 - t0);
    }

    usleep(20000);

    /* ---- 删除速率 ---- */
    {
        long long t0 = bm_now_ns();
        for (int i = 0; i < n; i++)
        {
            char name[32];
            (void)snprintf(name, sizeof(name), TFILE_FMT, i);
            unlink(name);
        }
        long long t1 = bm_now_ns();
        bm_print_rate("File deletion (unlink)", n, t1 - t0);
    }
}

/* ================================================================
 * 4. 目录操作速率
 * ================================================================ */

static void bm_fs_dir(void)
{
    bm_print_sep("FS: Directory mkdir/rmdir Rate");

    int n = DIR_COUNT;

    /* ---- 创建目录 ---- */
    {
        long long t0 = bm_now_ns();
        for (int i = 0; i < n; i++)
        {
            char name[32];
            (void)snprintf(name, sizeof(name), TDIR_FMT, i);
            mkdir(name);
        }
        long long t1 = bm_now_ns();
        bm_print_rate("mkdir (200 dirs)", n, t1 - t0);
    }

    usleep(20000);

    /* ---- 删除目录 ---- */
    {
        long long t0 = bm_now_ns();
        for (int i = 0; i < n; i++)
        {
            char name[32];
            (void)snprintf(name, sizeof(name), TDIR_FMT, i);
            rmdir(name);
        }
        long long t1 = bm_now_ns();
        bm_print_rate("rmdir (200 dirs)", n, t1 - t0);
    }
}

/* ================================================================
 * 套件入口
 * ================================================================ */

void bm_fs_run_all(void)
{
    printf("\n  --- File System Benchmarks (ramfs /) ---\n");

    /* 确保没有残留 */
    fs_cleanup();

    bm_fs_write();
    usleep(50000);

    bm_fs_read();
    usleep(50000);

    bm_fs_create();
    usleep(50000);

    bm_fs_dir();

    /* 最终清理 */
    fs_cleanup();
}
