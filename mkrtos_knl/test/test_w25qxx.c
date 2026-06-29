/**
 * @file test_w25qxx.c
 * @author ATShining (1358745329@qq.com)
 * @brief W25Qxx SPI NOR Flash 驱动测试
 * @version 0.1
 * @date 2026-06-24
 *
 * @copyright Copyright (c) 2026
 *
 * 注意：部分测试为破坏性（擦除/写入），仅适用于 QEMU 模拟环境。
 *       测试使用高位块号（block 4000+），避免覆盖 boot/kernel/appfs 区域。
 */

#include <test.h>
#include <blkdev.h>
#include <vfs.h>
#include <string.h>

/* ================================================================
 * 辅助宏
 * ================================================================ */

#define W25QXX_DEV_NAME         "flash-spi1"
#define W25QXX_BLOCK_SIZE       4096
#define W25Q128_BLOCK_COUNT     4096    /* 16MB / 4KB */
#define TEST_SAFE_BLOCK         4000    /* 远离 boot/kernel/appfs */

/* 自定义 ioctl（与驱动中定义一致） */
#define W25QXX_IOC_BLOCK_ERASE_32K  0x10
#define W25QXX_IOC_BLOCK_ERASE_64K  0x11
#define W25QXX_IOC_CHIP_ERASE       0x12

/* ================================================================
 * 辅助：获取设备指针
 * ================================================================ */

static mk_blkdev_t *w25qxx_get_dev(void)
{
    mk_blkdev_t *dev = mk_blkdev_find(W25QXX_DEV_NAME);
    return dev; /* 调用者负责 mk_blkdev_put */
}

/* ================================================================
 * 测试用例 1：devfs 可见性
 * ================================================================ */

#if IS_ENABLED(CONFIG_VFS)
static int test_w25qxx_devfs_visible(void)
{
    struct stat st;
    int ret;

    ret = mk_vfs_stat("/dev/" W25QXX_DEV_NAME, &st);
    TEST_ASSERT(ret == 0, "mk_vfs_stat /dev/" W25QXX_DEV_NAME " should succeed");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFBLK,
                W25QXX_DEV_NAME " should be S_IFBLK in devfs");
    TEST_ASSERT(st.st_blksize == W25QXX_BLOCK_SIZE,
                "st_blksize should be 4096");
    TEST_ASSERT(st.st_size == (uint32_t)W25QXX_BLOCK_SIZE * W25Q128_BLOCK_COUNT,
                "st_size should be 16MB");

    return 0;
}
#endif /* CONFIG_VFS */

/* ================================================================
 * 测试用例 2：IOCTL_GET_GEOM 几何信息
 * ================================================================ */

static int test_w25qxx_get_geom(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    mk_blkdev_geom_t geom;
    int ret = mk_blkdev_ioctl(dev, MK_BLKDEV_IOC_GET_GEOM, &geom);
    TEST_ASSERT(ret == 0, "MK_BLKDEV_IOC_GET_GEOM should succeed");

    TEST_ASSERT(geom.block_size == 4096,
                "block_size should be 4096");
    TEST_ASSERT(geom.block_count == W25Q128_BLOCK_COUNT,
                "block_count should be 4096 (16MB/4KB) for W25Q128");
    TEST_ASSERT(geom.read_size == 1,
                "read_size should be 1");
    TEST_ASSERT(geom.write_size == 1,
                "write_size should be 1");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 3：参数校验
 * ================================================================ */

static int test_w25qxx_param_validation(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[64];
    int ret;

    /* NULL buf */
    ret = mk_blkdev_read(dev, 0, 0, NULL, 16);
    TEST_ASSERT(ret != 0, "read with NULL buf should fail");

    ret = mk_blkdev_write(dev, 0, 0, NULL, 16);
    TEST_ASSERT(ret != 0, "write with NULL buf should fail");

    /* 超范围块号 */
    uint32_t bad_block = W25Q128_BLOCK_COUNT;
    ret = mk_blkdev_read(dev, bad_block, 0, buf, 16);
    TEST_ASSERT(ret != 0, "read out-of-range block should fail");

    ret = mk_blkdev_write(dev, bad_block, 0, buf, 16);
    TEST_ASSERT(ret != 0, "write out-of-range block should fail");

    ret = mk_blkdev_erase(dev, bad_block);
    TEST_ASSERT(ret != 0, "erase out-of-range block should fail");

    /* 跨块边界 */
    ret = mk_blkdev_read(dev, 0, W25QXX_BLOCK_SIZE - 1, buf, 2);
    TEST_ASSERT(ret != 0, "read crossing block boundary should fail");

    ret = mk_blkdev_write(dev, 0, W25QXX_BLOCK_SIZE - 1, buf, 2);
    TEST_ASSERT(ret != 0, "write crossing block boundary should fail");

    /* NULL ioctl arg */
    ret = mk_blkdev_ioctl(dev, MK_BLKDEV_IOC_GET_GEOM, NULL);
    TEST_ASSERT(ret != 0, "GET_GEOM with NULL arg should fail");

    /* NULL ioctl arg for block erase */
    ret = mk_blkdev_ioctl(dev, W25QXX_IOC_BLOCK_ERASE_32K, NULL);
    TEST_ASSERT(ret != 0, "BLOCK_ERASE_32K with NULL arg should fail");

    ret = mk_blkdev_ioctl(dev, W25QXX_IOC_BLOCK_ERASE_64K, NULL);
    TEST_ASSERT(ret != 0, "BLOCK_ERASE_64K with NULL arg should fail");

    /* 32K 块擦除对齐检查：未对齐的块号应该失败 */
    uint32_t unaligned_block = 1;  /* 不是 8 的倍数 */
    ret = mk_blkdev_ioctl(dev, W25QXX_IOC_BLOCK_ERASE_32K, &unaligned_block);
    TEST_ASSERT(ret != 0, "BLOCK_ERASE_32K with unaligned block should fail");

    /* 64K 块擦除对齐检查 */
    ret = mk_blkdev_ioctl(dev, W25QXX_IOC_BLOCK_ERASE_64K, &unaligned_block);
    TEST_ASSERT(ret != 0, "BLOCK_ERASE_64K with unaligned block should fail");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 4：擦除 → 写入 → 读出
 *
 * 使用 TEST_SAFE_BLOCK (4000)，远离 boot/kernel/appfs 区域。
 * 操作后恢复为擦除态（全 0xFF）。
 * ================================================================ */

static int test_w25qxx_erase_write_read(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[256];
    uint8_t verify[256];
    int ret;
    uint32_t block = TEST_SAFE_BLOCK;

    /* 1. 擦除目标块 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "erase test block should succeed");

    /* 2. 验证擦除后全为 0xFF */
    memset(verify, 0, sizeof(verify));
    ret = mk_blkdev_read(dev, block, 0, verify, sizeof(verify));
    TEST_ASSERT(ret == 0, "read after erase should succeed");
    for (int i = 0; i < (int)sizeof(verify); i++)
    {
        if (verify[i] != 0xFF)
        {
            mk_printk("  verify[%d] = 0x%02X (expected 0xFF)\n", i, verify[i]);
            TEST_ASSERT(0, "erased bytes should be 0xFF");
            break;
        }
    }

    /* 3. 写入测试数据 */
    const char *test_str = "W25Qxx SPI Flash Test Pattern v0.1";
    size_t test_len = strlen(test_str) + 1;
    ret = mk_blkdev_write(dev, block, 0, (const uint8_t *)test_str,
                        (uint32_t)test_len);
    TEST_ASSERT(ret == 0, "write test pattern should succeed");

    /* 4. 读出并比较 */
    memset(buf, 0, sizeof(buf));
    ret = mk_blkdev_read(dev, block, 0, buf, (uint32_t)test_len);
    TEST_ASSERT(ret == 0, "read back test pattern should succeed");
    TEST_ASSERT(memcmp(buf, test_str, test_len) == 0,
                "read back data should match written pattern");

    /* 5. 跨页写入（写入超过 256 字节，跨越页边界） */
    uint32_t cross_offset = 200;  /* 离页边界 56 字节 */
    uint8_t cross_data[128];
    for (int i = 0; i < 128; i++)
        cross_data[i] = (uint8_t)(i & 0xFF);

    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "erase before cross-page write should succeed");

    ret = mk_blkdev_write(dev, block, cross_offset, cross_data, 128);
    TEST_ASSERT(ret == 0, "cross-page write should succeed");

    memset(verify, 0, sizeof(verify));
    ret = mk_blkdev_read(dev, block, cross_offset, verify, 128);
    TEST_ASSERT(ret == 0, "cross-page read should succeed");
    TEST_ASSERT(memcmp(verify, cross_data, 128) == 0,
                "cross-page data should match");

    /* 6. 恢复：擦除测试块 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "final erase of test block should succeed");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 5：小块擦除 → 部分写入 → 部分读出
 *
 * 只写块中间的一小段，检查前后未写入区域仍为 0xFF。
 * ================================================================ */

static int test_w25qxx_partial_write(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[64];
    uint8_t verify[64];
    int ret;
    uint32_t block = TEST_SAFE_BLOCK + 1;

    /* 1. 擦除 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "erase should succeed");

    /* 2. 在 offset=100 处写入 64 字节 */
    memset(buf, 0xA5, sizeof(buf));
    ret = mk_blkdev_write(dev, block, 100, buf, sizeof(buf));
    TEST_ASSERT(ret == 0, "partial write should succeed");

    /* 3. 验证写入区域 */
    memset(verify, 0, sizeof(verify));
    ret = mk_blkdev_read(dev, block, 100, verify, sizeof(verify));
    TEST_ASSERT(ret == 0, "partial read should succeed");
    for (int i = 0; i < (int)sizeof(verify); i++)
    {
        if (verify[i] != 0xA5)
        {
            mk_printk("  offset %d: 0x%02X (expected 0xA5)\n", 100 + i, verify[i]);
            TEST_ASSERT(0, "written area mismatch");
            break;
        }
    }

    /* 4. 验证写入前区域仍为 0xFF */
    memset(verify, 0, sizeof(verify));
    ret = mk_blkdev_read(dev, block, 0, verify, sizeof(verify));
    TEST_ASSERT(ret == 0, "read before written area should succeed");
    for (int i = 0; i < (int)sizeof(verify); i++)
    {
        if (verify[i] != 0xFF)
        {
            mk_printk("  offset %d: 0x%02X (expected 0xFF)\n", i, verify[i]);
            TEST_ASSERT(0, "unwritten area should remain 0xFF");
            break;
        }
    }

    /* 5. 恢复 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "final erase should succeed");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 6：32KB 块擦除 ioctl
 *
 * 使用 8-block 对齐的块号。写入 → 32KB 擦除 → 验证全 FF。
 * ================================================================ */

static int test_w25qxx_block_erase_32k(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    /* 使用 8-block 对齐的块号 */
    uint32_t aligned_block = 4032; /* 4032 = 63 * 64... no, 4032 / 8 = 504, aligned */
    uint8_t verify[256];
    int ret;

    /* 1. 先在第一个 block 写入数据 */
    ret = mk_blkdev_erase(dev, aligned_block);
    TEST_ASSERT(ret == 0, "erase before test should succeed");

    memset(verify, 0xCC, sizeof(verify));
    ret = mk_blkdev_write(dev, aligned_block, 0, verify, sizeof(verify));
    TEST_ASSERT(ret == 0, "pre-write should succeed");

    /* 2. 执行 32KB 块擦除 */
    ret = mk_blkdev_ioctl(dev, W25QXX_IOC_BLOCK_ERASE_32K, &aligned_block);
    TEST_ASSERT(ret == 0, "32K block erase should succeed");

    /* 3. 验证该 32KB 区域内所有 8 个 block 均为 0xFF */
    for (uint32_t b = aligned_block; b < aligned_block + 8; b++)
    {
        memset(verify, 0, sizeof(verify));
        ret = mk_blkdev_read(dev, b, 0, verify, sizeof(verify));
        TEST_ASSERT(ret == 0, "read after 32K erase should succeed");
        for (int i = 0; i < (int)sizeof(verify); i++)
        {
            if (verify[i] != 0xFF)
            {
                mk_printk("  block %u offset %d: 0x%02X\n",
                       (unsigned int)b, i, verify[i]);
                TEST_ASSERT(0, "32K erased area should be 0xFF");
                break;
            }
        }
    }

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 7：64KB 块擦除 ioctl
 *
 * 使用 16-block 对齐的块号。
 * ================================================================ */

static int test_w25qxx_block_erase_64k(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    /* 使用 16-block 对齐的块号 */
    uint32_t aligned_block = 4048; /* 4048 / 16 = 253 */
    uint8_t verify[256];
    int ret;

    /* 1. 先写入数据 */
    ret = mk_blkdev_erase(dev, aligned_block);
    TEST_ASSERT(ret == 0, "erase before test should succeed");

    memset(verify, 0xDD, sizeof(verify));
    ret = mk_blkdev_write(dev, aligned_block, 0, verify, sizeof(verify));
    TEST_ASSERT(ret == 0, "pre-write should succeed");

    /* 2. 执行 64KB 块擦除 */
    ret = mk_blkdev_ioctl(dev, W25QXX_IOC_BLOCK_ERASE_64K, &aligned_block);
    TEST_ASSERT(ret == 0, "64K block erase should succeed");

    /* 3. 验证该 64KB 区域内所有 16 个 block 均为 0xFF */
    for (uint32_t b = aligned_block; b < aligned_block + 16; b++)
    {
        memset(verify, 0, sizeof(verify));
        ret = mk_blkdev_read(dev, b, 0, verify, sizeof(verify));
        TEST_ASSERT(ret == 0, "read after 64K erase should succeed");
        for (int i = 0; i < (int)sizeof(verify); i++)
        {
            if (verify[i] != 0xFF)
            {
                mk_printk("  block %u offset %d: 0x%02X\n",
                       (unsigned int)b, i, verify[i]);
                TEST_ASSERT(0, "64K erased area should be 0xFF");
                break;
            }
        }
    }

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 8：多次擦写循环
 *
 * 验证连续擦写不会出现状态机错乱（如 WEL/BUSY 未正确处理）。
 * ================================================================ */

static int test_w25qxx_erase_write_cycle(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[32];
    uint8_t verify[32];
    int ret;
    uint32_t block = TEST_SAFE_BLOCK + 3;

    for (int cycle = 0; cycle < 5; cycle++)
    {
        /* 擦除 */
        ret = mk_blkdev_erase(dev, block);
        TEST_ASSERT(ret == 0, "erase should succeed in cycle");

        /* 写入不同数据 */
        for (int i = 0; i < (int)sizeof(buf); i++)
            buf[i] = (uint8_t)(0xA0 + cycle + i);
        ret = mk_blkdev_write(dev, block, 0, buf, sizeof(buf));
        TEST_ASSERT(ret == 0, "write should succeed in cycle");

        /* 读出验证 */
        memset(verify, 0, sizeof(verify));
        ret = mk_blkdev_read(dev, block, 0, verify, sizeof(verify));
        TEST_ASSERT(ret == 0, "read should succeed in cycle");
        TEST_ASSERT(memcmp(buf, verify, sizeof(buf)) == 0,
                    "data should match after each cycle");
    }

    /* 恢复 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "final erase should succeed");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 9：多种数据模式
 *
 * 验证 0x00 / 0xFF / 0xAA / 0x55 / walking-1 等特征模式
 * 不会因硬件或协议问题产生位翻转。
 * ================================================================ */

static int test_w25qxx_data_patterns(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[256];
    uint8_t verify[256];
    int ret;
    uint32_t block = TEST_SAFE_BLOCK + 4;

    /* 模式列表 */
    static const uint8_t patterns[][4] = {
        {0x00, 0x00, 0x00, 0x00},  /* 全零 */
        {0xFF, 0xFF, 0xFF, 0xFF},  /* 全一 */
        {0xAA, 0xAA, 0xAA, 0xAA},  /* 交替 10101010 */
        {0x55, 0x55, 0x55, 0x55},  /* 交替 01010101 */
        {0xA5, 0x5A, 0xA5, 0x5A},  /* 混合 */
    };
    const int pattern_count = (int)(sizeof(patterns) / sizeof(patterns[0]));

    for (int p = 0; p < pattern_count; p++)
    {
        /* 填充模式 */
        for (int i = 0; i < (int)sizeof(buf); i++)
            buf[i] = patterns[p][i & 3];

        /* 擦除 → 写入 → 读出 → 比较 */
        ret = mk_blkdev_erase(dev, block);
        TEST_ASSERT(ret == 0, "erase before pattern write should succeed");

        ret = mk_blkdev_write(dev, block, 0, buf, sizeof(buf));
        TEST_ASSERT(ret == 0, "pattern write should succeed");

        memset(verify, 0, sizeof(verify));
        ret = mk_blkdev_read(dev, block, 0, verify, sizeof(verify));
        TEST_ASSERT(ret == 0, "pattern read should succeed");
        TEST_ASSERT(memcmp(buf, verify, sizeof(buf)) == 0,
                    "pattern data should match");

        /* walking-1: 只有 1 bit 置位，逐位移动（需先擦除再写） */
        for (int bit = 0; bit < 8; bit++)
        {
            uint8_t val = (uint8_t)(1 << bit);

            ret = mk_blkdev_erase(dev, block);
            TEST_ASSERT(ret == 0, "walking-1 erase should succeed");

            memset(buf, val, 32);
            ret = mk_blkdev_write(dev, block, 0, buf, 32);
            TEST_ASSERT(ret == 0, "walking-1 write should succeed");

            memset(verify, 0, 32);
            ret = mk_blkdev_read(dev, block, 0, verify, 32);
            TEST_ASSERT(ret == 0, "walking-1 read should succeed");
            TEST_ASSERT(memcmp(buf, verify, 32) == 0,
                        "walking-1 data should match");
        }
    }

    /* 恢复 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "final erase should succeed");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 10：块内偏移边界
 *
 * 验证在关键偏移位置写入的正确性：0（起始）、255（页末前1字节）、
 * 256（第二页起始）、4095（块末前1字节）。
 * ================================================================ */

static int test_w25qxx_offset_boundaries(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[64];
    uint8_t verify[64];
    int ret;
    uint32_t block = TEST_SAFE_BLOCK + 5;

    /* 测试的偏移位置 */
    static const uint32_t offsets[] = {
        0,      /* 块起始 */
        255,    /* 页末前 1 字节（跨页写入起点） */
        256,    /* 第二页起始 */
        4095,   /* 块末前 1 字节（单字节写入） */
    };
    const int off_count = (int)(sizeof(offsets) / sizeof(offsets[0]));

    for (int i = 0; i < off_count; i++)
    {
        uint32_t off = offsets[i];
        uint32_t write_len = (off == 4095) ? 1 : 64;  /* 最后一个只写1字节 */

        ret = mk_blkdev_erase(dev, block);
        TEST_ASSERT(ret == 0, "erase before offset test should succeed");

        /* 写入特征数据 */
        for (int j = 0; j < (int)write_len; j++)
            buf[j] = (uint8_t)(0x80 + i + j);
        ret = mk_blkdev_write(dev, block, off, buf, write_len);
        TEST_ASSERT(ret == 0, "write at boundary offset should succeed");

        /* 读出验证 */
        memset(verify, 0, sizeof(verify));
        ret = mk_blkdev_read(dev, block, off, verify, write_len);
        TEST_ASSERT(ret == 0, "read at boundary offset should succeed");
        TEST_ASSERT(memcmp(buf, verify, write_len) == 0,
                    "boundary offset data should match");

        /* 如果是中间偏移，检查前后区域未被修改 */
        if (off >= 64)
        {
            memset(verify, 0, 32);
            ret = mk_blkdev_read(dev, block, 0, verify, 32);
            TEST_ASSERT(ret == 0, "read before written area should succeed");
            for (int k = 0; k < 32; k++)
            {
                if (verify[k] != 0xFF)
                {
                    TEST_ASSERT(0, "area before written offset should be 0xFF");
                    break;
                }
            }
        }
    }

    /* 恢复 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "final erase should succeed");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 11：连续多块操作
 *
 * 对 3 个连续 block 分别写入不同数据，验证互不干扰。
 * ================================================================ */

static int test_w25qxx_multi_block(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint8_t buf[128];
    uint8_t verify[128];
    int ret;
    uint32_t base_block = TEST_SAFE_BLOCK + 6;
    const int block_count = 3;

    /* 擦除所有测试块 */
    for (int b = 0; b < block_count; b++)
    {
        ret = mk_blkdev_erase(dev, base_block + (uint32_t)b);
        TEST_ASSERT(ret == 0, "multi-block erase should succeed");
    }

    /* 每个块写入不同的特征数据 */
    for (int b = 0; b < block_count; b++)
    {
        for (int j = 0; j < (int)sizeof(buf); j++)
            buf[j] = (uint8_t)(0x10 * (b + 1) + j);
        ret = mk_blkdev_write(dev, base_block + (uint32_t)b, 0, buf, sizeof(buf));
        TEST_ASSERT(ret == 0, "multi-block write should succeed");
    }

    /* 逐一读出验证，确保互不干扰 */
    for (int b = 0; b < block_count; b++)
    {
        for (int j = 0; j < (int)sizeof(buf); j++)
            buf[j] = (uint8_t)(0x10 * (b + 1) + j);

        memset(verify, 0, sizeof(verify));
        ret = mk_blkdev_read(dev, base_block + (uint32_t)b, 0, verify, sizeof(verify));
        TEST_ASSERT(ret == 0, "multi-block read should succeed");
        TEST_ASSERT(memcmp(buf, verify, sizeof(buf)) == 0,
                    "multi-block data should match");

        /* 确保邻近块未被修改 */
        if (b > 0)
        {
            uint8_t prev[16];
            memset(prev, 0, sizeof(prev));
            ret = mk_blkdev_read(dev, base_block + (uint32_t)(b - 1), 0, prev, sizeof(prev));
            TEST_ASSERT(ret == 0, "neighbor block read should succeed");

            uint8_t expected_prev[16];
            for (int j = 0; j < 16; j++)
                expected_prev[j] = (uint8_t)(0x10 * b + j);
            TEST_ASSERT(memcmp(prev, expected_prev, 16) == 0,
                        "previous block should be unmodified");
        }
    }

    /* 恢复 */
    for (int b = 0; b < block_count; b++)
    {
        ret = mk_blkdev_erase(dev, base_block + (uint32_t)b);
        TEST_ASSERT(ret == 0, "multi-block final erase should succeed");
    }

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试用例 12：引用计数
 *
 * 验证 mk_blkdev_find/put 的引用计数正确增减。
 * ================================================================ */

static int test_w25qxx_ref_count(void)
{
    mk_blkdev_t *dev1, *dev2, *dev3;

    /* 连续 3 次 find */
    dev1 = mk_blkdev_find(W25QXX_DEV_NAME);
    TEST_ASSERT(dev1 != NULL, "first mk_blkdev_find should succeed");

    dev2 = mk_blkdev_find(W25QXX_DEV_NAME);
    TEST_ASSERT(dev2 != NULL, "second mk_blkdev_find should succeed");
    TEST_ASSERT(dev1 == dev2, "same device should be returned for multiple finds");

    dev3 = mk_blkdev_find(W25QXX_DEV_NAME);
    TEST_ASSERT(dev3 != NULL, "third mk_blkdev_find should succeed");
    TEST_ASSERT(dev1 == dev3, "same device should be returned");

    /* 归还引用 */
    mk_blkdev_put(dev1);
    mk_blkdev_put(dev2);
    mk_blkdev_put(dev3);

    /* 归还后仍可重新获取（说明未被销毁） */
    dev1 = mk_blkdev_find(W25QXX_DEV_NAME);
    TEST_ASSERT(dev1 != NULL, "mk_blkdev_find should succeed after put");
    mk_blkdev_put(dev1);

    /* 查找不存在的设备 */
    mk_blkdev_t *ghost = mk_blkdev_find("nonexistent_device_xyz");
    TEST_ASSERT(ghost == NULL, "find nonexistent device should return NULL");

    return 0;
}

/* ================================================================
 * 测试用例 13：大数据传输（近块大小、跨多页）
 *
 * 写入接近 block_size (4096) 的数据，验证跨页处理正确。
 * 注意：w25qxx 单次最多写一个 block，此处用 4000 字节测试。
 * ================================================================ */

static int test_w25qxx_large_transfer(void)
{
    mk_blkdev_t *dev = w25qxx_get_dev();
    TEST_ASSERT(dev != NULL, "mk_blkdev_find should find " W25QXX_DEV_NAME);

    uint32_t block = TEST_SAFE_BLOCK + 7;
    int ret;

    /* 1024 字节跨越 4 页（每页 256 字节），足以覆盖跨页路径 */
    #define LARGE_SIZE 1024
    static uint8_t large_buf[LARGE_SIZE];
    static uint8_t large_verify[LARGE_SIZE];

    /* 填充递增数据 */
    for (int i = 0; i < LARGE_SIZE; i++)
        large_buf[i] = (uint8_t)(i & 0xFF);

    /* 擦除 → 写入 → 读出验证 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "erase before large write should succeed");

    ret = mk_blkdev_write(dev, block, 0, large_buf, LARGE_SIZE);
    TEST_ASSERT(ret == 0, "large write should succeed (1024 bytes, 4 pages)");

    memset(large_verify, 0, LARGE_SIZE);
    ret = mk_blkdev_read(dev, block, 0, large_verify, LARGE_SIZE);
    TEST_ASSERT(ret == 0, "large read should succeed");
    TEST_ASSERT(memcmp(large_buf, large_verify, LARGE_SIZE) == 0,
                "large transfer data should match");

    /* 验证块末 96 字节未被写入（仍为 0xFF） */
    {
        uint8_t tail[96];
        memset(tail, 0, sizeof(tail));
        ret = mk_blkdev_read(dev, block, W25QXX_BLOCK_SIZE - 96, tail, 96);
        TEST_ASSERT(ret == 0, "read tail area should succeed");
        for (int i = 0; i < 96; i++)
        {
            if (tail[i] != 0xFF)
            {
                TEST_ASSERT(0, "unwritten tail area should remain 0xFF");
                break;
            }
        }
    }

    /* 恢复 */
    ret = mk_blkdev_erase(dev, block);
    TEST_ASSERT(ret == 0, "final erase should succeed");

    mk_blkdev_put(dev);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t w25qxx_tests[] = {
#if IS_ENABLED(CONFIG_VFS)
    {"w25qxx_devfs_visible",        test_w25qxx_devfs_visible},
#endif
    {"w25qxx_get_geom",             test_w25qxx_get_geom},
    {"w25qxx_param_validation",     test_w25qxx_param_validation},
    {"w25qxx_erase_write_read",     test_w25qxx_erase_write_read},
    {"w25qxx_partial_write",        test_w25qxx_partial_write},
    {"w25qxx_data_patterns",        test_w25qxx_data_patterns},
    {"w25qxx_offset_boundaries",    test_w25qxx_offset_boundaries},
    {"w25qxx_multi_block",          test_w25qxx_multi_block},
    {"w25qxx_block_erase_32k",      test_w25qxx_block_erase_32k},
    {"w25qxx_block_erase_64k",      test_w25qxx_block_erase_64k},
    {"w25qxx_erase_write_cycle",    test_w25qxx_erase_write_cycle},
    {"w25qxx_ref_count",            test_w25qxx_ref_count},
    {"w25qxx_large_transfer",       test_w25qxx_large_transfer},
};

test_suite_t w25qxx_test_suite = {
    .name  = "w25qxx",
    .tests = w25qxx_tests,
    .count = ARRARY_LEN(w25qxx_tests),
};
