/**
 * @file test_blkdev.c
 * @author ATShining (1358745329@qq.com)
 * @brief 块设备框架测试
 * @version 0.2
 * @date 2026-06-16
 *
 * @copyright Copyright (c) 2026
 *
 * 注意：已注册到全局链表的设备必须用 static 或 mk_kmem_alloc，
 *       不能用栈变量（函数返回后链表节点被破坏）。
 */
#include <test.h>
#include <blkdev.h>
#include <chardev.h>
#include <devfs.h>
#include <vfs.h>
#include <string.h>
#include <kmem.h>

/* ================================================================
 * 测试辅助：Mock RAM 块设备
 * ================================================================ */

#define MOCK_BLOCK_SIZE   256
#define MOCK_BLOCK_COUNT  8
#define MOCK_TOTAL_SIZE   (MOCK_BLOCK_SIZE * MOCK_BLOCK_COUNT)

static uint8_t mock_storage[MOCK_TOTAL_SIZE];
static int mock_is_erased[MOCK_BLOCK_COUNT];

static void mock_reset(void)
{
    memset(mock_storage, 0xFF, MOCK_TOTAL_SIZE);
    for (int i = 0; i < MOCK_BLOCK_COUNT; i++)
        mock_is_erased[i] = 1;
}

static int mock_blk_read(void *priv, uint32_t block, uint32_t off,
                          void *buf, uint32_t size)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT || off + size > MOCK_BLOCK_SIZE)
        return -1;
    memcpy(buf, mock_storage + block * MOCK_BLOCK_SIZE + off, size);
    return 0;
}

static int mock_blk_write(void *priv, uint32_t block, uint32_t off,
                           const void *buf, uint32_t size)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT || off + size > MOCK_BLOCK_SIZE)
        return -1;
    if (!mock_is_erased[block])
        return -1;
    memcpy(mock_storage + block * MOCK_BLOCK_SIZE + off, buf, size);
    return 0;
}

static int mock_blk_erase(void *priv, uint32_t block)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT)
        return -1;
    memset(mock_storage + block * MOCK_BLOCK_SIZE, 0xFF, MOCK_BLOCK_SIZE);
    mock_is_erased[block] = 1;
    return 0;
}

static int mock_blk_sync(void *priv)
{
    (void)priv;
    return 0;
}

static int mock_blk_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv; (void)cmd; (void)arg;
    return 0;
}

static const mk_blkdev_ops_t mock_blk_ops = {
    .read  = mock_blk_read,
    .write = mock_blk_write,
    .erase = mock_blk_erase,
    .sync  = mock_blk_sync,
    .ioctl = mock_blk_ioctl,
};

static mk_blkdev_t mock_blk = {
    .name        = "mockblk0",
    .priv        = NULL,
    .ops         = &mock_blk_ops,
    .block_size  = MOCK_BLOCK_SIZE,
    .block_count = MOCK_BLOCK_COUNT,
    .read_size   = 1,
    .write_size  = 1,
};

/* ================================================================
 * mk_blkdev_foreach 辅助回调
 * ================================================================ */

struct count_ctx {
    int count;
};

static int blkdev_count_cb(mk_blkdev_t *dev, void *arg)
{
    struct count_ctx *c = (struct count_ctx *)arg;
    (void)dev;
    c->count++;
    return 0;
}

/* ================================================================
 * 测试用例 1：注册与查找
 * ================================================================ */

static int test_blkdev_register_find(void)
{
    mock_reset();
    mk_blkdev_t *found;

    int ret = mk_blkdev_register(&mock_blk);
    TEST_ASSERT(ret == 0, "mk_blkdev_register should return 0");

    found = mk_blkdev_find("mockblk0");
    TEST_ASSERT(found == &mock_blk,
                "mk_blkdev_find should return registered device");
    mk_blkdev_put(found);

    found = mk_blkdev_find("ghost_device");
    TEST_ASSERT(found == NULL,
                "mk_blkdev_find should return NULL for unknown device");

    /* 同名冲突 */
    mk_blkdev_t dup = {
        .name = "mockblk0", .priv = NULL, .ops = &mock_blk_ops,
        .block_size = MOCK_BLOCK_SIZE, .block_count = MOCK_BLOCK_COUNT,
        .read_size = 1, .write_size = 1,
    };
    ret = mk_blkdev_register(&dup);
    TEST_ASSERT(ret != 0, "mk_blkdev_register duplicate name should fail");

    return 0;
}

/* ================================================================
 * 测试用例 2：读、写、擦除、同步
 * ================================================================ */

static int test_blkdev_read_write_erase(void)
{
    mock_reset();
    uint8_t buf[MOCK_BLOCK_SIZE];
    int ret;

    ret = mk_blkdev_erase(&mock_blk, 0);
    TEST_ASSERT(ret == 0, "mk_blkdev_erase block 0 should succeed");

    const char *data = "hello block device";
    ret = mk_blkdev_write(&mock_blk, 0, 0, (const uint8_t *)data, strlen(data) + 1);
    TEST_ASSERT(ret == 0, "mk_blkdev_write should succeed after erase");

    memset(buf, 0, sizeof(buf));
    ret = mk_blkdev_read(&mock_blk, 0, 0, buf, strlen(data) + 1);
    TEST_ASSERT(ret == 0, "mk_blkdev_read should succeed");
    TEST_ASSERT(strcmp((char *)buf, data) == 0,
                "mk_blkdev_read should return written data");

    ret = mk_blkdev_sync(&mock_blk);
    TEST_ASSERT(ret == 0, "mk_blkdev_sync should succeed");

    /* 跨块偏移读写 */
    ret = mk_blkdev_erase(&mock_blk, 3);
    TEST_ASSERT(ret == 0, "erase block 3");
    memset(buf, 0xAB, 50);
    ret = mk_blkdev_write(&mock_blk, 3, 100, buf, 50);
    TEST_ASSERT(ret == 0, "write block 3 offset 100");
    memset(buf, 0, 50);
    ret = mk_blkdev_read(&mock_blk, 3, 100, buf, 50);
    TEST_ASSERT(ret == 0, "read back block 3 offset 100");
    for (int i = 0; i < 50; i++)
        if (buf[i] != 0xAB) { TEST_ASSERT(0, "data mismatch at cross-block read"); break; }

    return 0;
}

/* ================================================================
 * 测试用例 3：参数校验
 * ================================================================ */

static int test_blkdev_param_validation(void)
{
    mock_reset();
    int ret;

    ret = mk_blkdev_register(NULL);
    TEST_ASSERT(ret != 0, "mk_blkdev_register(NULL) should fail");

    mk_blkdev_t no_name = {
        .name = NULL, .priv = NULL, .ops = &mock_blk_ops,
        .block_size = 256, .block_count = 4, .read_size = 1, .write_size = 1,
    };
    ret = mk_blkdev_register(&no_name);
    TEST_ASSERT(ret != 0, "mk_blkdev_register(no name) should fail");

    mk_blkdev_t *found = mk_blkdev_find(NULL);
    TEST_ASSERT(found == NULL, "mk_blkdev_find(NULL) should return NULL");

    uint8_t tmp[16];
    ret = mk_blkdev_read(NULL, 0, 0, tmp, 16);
    TEST_ASSERT(ret < 0, "mk_blkdev_read(NULL) should fail");
    ret = mk_blkdev_write(NULL, 0, 0, tmp, 16);
    TEST_ASSERT(ret < 0, "mk_blkdev_write(NULL) should fail");
    ret = mk_blkdev_erase(NULL, 0);
    TEST_ASSERT(ret < 0, "mk_blkdev_erase(NULL) should fail");

    ret = mk_blkdev_erase(&mock_blk, MOCK_BLOCK_COUNT);
    TEST_ASSERT(ret != 0, "erase out-of-range block should fail");

    ret = mk_blkdev_erase(&mock_blk, 0);
    TEST_ASSERT(ret == 0, "erase block 0 for range test");
    ret = mk_blkdev_write(&mock_blk, 0, MOCK_BLOCK_SIZE, tmp, 1);
    TEST_ASSERT(ret != 0, "write at offset==block_size should fail");

    /* ioctl NULL ops */
    mk_blkdev_t no_ioctl = { .name = "no_ioctl", .priv = NULL, .ops = NULL };
    ret = mk_blkdev_ioctl(&no_ioctl, 0, NULL);
    TEST_ASSERT(ret < 0, "mk_blkdev_ioctl with NULL ops should fail");

    mk_blkdev_t minimal = {
        .name = "minimal", .priv = NULL, .ops = &mock_blk_ops,
        .block_size = 256, .block_count = 4, .read_size = 1, .write_size = 1,
    };
    ret = mk_blkdev_erase(&minimal, 0);
    TEST_ASSERT(ret == 0, "erase with valid ops should work");

    return 0;
}

/* ================================================================
 * 测试用例 4：分区（mk_kmem_alloc）
 * ================================================================ */

static int test_blkdev_partition(void)
{
    mock_reset();

    mk_blkdev_partition_t *part = mk_kmem_alloc(sizeof(mk_blkdev_partition_t));
    TEST_ASSERT(part != NULL, "mk_kmem_alloc partition should succeed");

    int ret = mk_blkdev_partition_create(&mock_blk, "part0", 2, 3, part);
    TEST_ASSERT(ret == 0, "mk_blkdev_partition_create should succeed");

    mk_blkdev_t *found = mk_blkdev_find("part0");
    TEST_ASSERT(found == &part->blkdev,
                "mk_blkdev_find partition should return partition blkdev");
    mk_blkdev_put(found);

    TEST_ASSERT(part->blkdev.block_size == MOCK_BLOCK_SIZE,
                "partition block_size should match parent");
    TEST_ASSERT(part->blkdev.block_count == 3,
                "partition block_count should be set");
    TEST_ASSERT(part->blkdev.read_size == 1,
                "partition read_size should match parent");
    TEST_ASSERT(part->blkdev.write_size == 1,
                "partition write_size should match parent");

    /* 分区写入 → 父设备验证 */
    ret = mk_blkdev_erase(&part->blkdev, 0);
    TEST_ASSERT(ret == 0, "partition erase block 0 should succeed");

    uint8_t data[32];
    memset(data, 0xDE, sizeof(data));
    ret = mk_blkdev_write(&part->blkdev, 0, 0, data, sizeof(data));
    TEST_ASSERT(ret == 0, "partition write should forward to parent");

    uint8_t verify[32];
    ret = mk_blkdev_read(&mock_blk, 2, 0, verify, sizeof(verify));
    TEST_ASSERT(ret == 0, "parent read should see partition data");
    TEST_ASSERT(memcmp(data, verify, sizeof(data)) == 0,
                "parent should see partition write at correct offset");

    /* 分区越界 */
    ret = mk_blkdev_erase(&part->blkdev, 3);
    TEST_ASSERT(ret != 0, "partition erase out-of-range should fail");

    /* 超出父设备范围 */
    {
        mk_blkdev_partition_t *bp = mk_kmem_alloc(sizeof(mk_blkdev_partition_t));
        TEST_ASSERT(bp != NULL, "mk_kmem_alloc bad_part should succeed");
        ret = mk_blkdev_partition_create(&mock_blk, "badpart", 6, 5, bp);
        TEST_ASSERT(ret != 0, "partition exceeding parent range should fail");
        mk_kmem_free(bp);
    }

    return 0;
}

/* ================================================================
 * 测试用例 5：遍历（mk_blkdev_foreach）
 * ================================================================ */

static int test_blkdev_traversal(void)
{
    mock_reset();

    /* 注册额外设备（static 持久化） */
    static mk_blkdev_t dev_a = {
        .name = "traverse_a", .priv = NULL, .ops = &mock_blk_ops,
        .block_size = 256, .block_count = 4, .read_size = 1, .write_size = 1,
    };
    static mk_blkdev_t dev_b = {
        .name = "traverse_b", .priv = NULL, .ops = &mock_blk_ops,
        .block_size = 256, .block_count = 4, .read_size = 1, .write_size = 1,
    };
    mk_blkdev_register(&dev_a);
    mk_blkdev_register(&dev_b);

    /* mk_blkdev_foreach 遍历计数 */
    struct count_ctx ctx = {0};
    mk_blkdev_foreach(blkdev_count_cb, &ctx);
    TEST_ASSERT(ctx.count >= 3,
                "traversal should find at least 3 devices (mockblk0 + traverse_a + traverse_b)");

    return 0;
}

/* ================================================================
 * 测试用例 6：devfs 集成
 * ================================================================ */

#if IS_ENABLED(CONFIG_VFS)
static int test_blkdev_devfs_visible(void)
{
    struct stat st;
    int ret;

    ret = mk_vfs_stat("/dev/mockblk0", &st);
    TEST_ASSERT(ret == 0, "mk_vfs_stat /dev/mockblk0 should succeed");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFBLK,
                "mockblk0 should be S_IFBLK in devfs");
    TEST_ASSERT(st.st_blksize == MOCK_BLOCK_SIZE,
                "st_blksize should match device block_size");
    TEST_ASSERT(st.st_size == MOCK_BLOCK_SIZE * MOCK_BLOCK_COUNT,
                "st_size should be block_size * block_count");

    ret = mk_vfs_stat("/dev/part0", &st);
    TEST_ASSERT(ret == 0, "mk_vfs_stat /dev/part0 should succeed");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFBLK,
                "part0 should be S_IFBLK in devfs");

    /* part0 由 test_blkdev_partition 创建，在此完成验证后销毁 */
    {
        mk_blkdev_t *part_dev = mk_blkdev_find("part0");
        if (part_dev)
        {
            mk_blkdev_put(part_dev); /* 释放 mk_blkdev_find 的引用 */
            mk_blkdev_partition_destroy((mk_blkdev_partition_t *)part_dev);
        }
    }

    return 0;
}
#endif /* CONFIG_VFS */

/* ================================================================
 * 测试用例 7：ioctl
 * ================================================================ */

static int test_blkdev_ioctl(void)
{
    mock_reset();

    int ret = mk_blkdev_ioctl(&mock_blk, 0, NULL);
    TEST_ASSERT(ret >= 0, "mk_blkdev_ioctl with valid device should not crash");

    const mk_blkdev_ops_t partial_ops = {
        .read  = mock_blk_read,
        .write = mock_blk_write,
    };
    mk_blkdev_t partial = {
        .name = "partial", .priv = NULL, .ops = &partial_ops,
        .block_size = 256, .block_count = 4, .read_size = 1, .write_size = 1,
    };

    uint8_t tmp[16];
    int ret2 = mk_blkdev_read(&partial, 0, 0, tmp, 16);
    TEST_ASSERT(ret2 == 0, "partial ops read should work");

    ret2 = mk_blkdev_erase(&partial, 0);
    TEST_ASSERT(ret2 < 0, "erase without ops should fail");

    ret2 = mk_blkdev_ioctl(&partial, 0, NULL);
    TEST_ASSERT(ret2 < 0, "ioctl without ops should fail");

    return 0;
}

static int test_blkdev_teardown(void) {
    // 注销设备
    mk_blkdev_unregister(&mock_blk);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t blkdev_tests[] = {
    {"blkdev_register_find",     test_blkdev_register_find},
    {"blkdev_read_write_erase",  test_blkdev_read_write_erase},
    {"blkdev_param_validation",  test_blkdev_param_validation},
    {"blkdev_partition",         test_blkdev_partition},
#if IS_ENABLED(CONFIG_VFS)
    {"blkdev_devfs_visible",     test_blkdev_devfs_visible}, /* 必须在 partition 之后销毁之前 */
#endif
    {"blkdev_traversal",         test_blkdev_traversal},
    {"mk_blkdev_ioctl",             test_blkdev_ioctl},
    {"blkdev_teardown",          test_blkdev_teardown},
};

test_suite_t blkdev_test_suite = {
    .name  = "blkdev",
    .tests = blkdev_tests,
    .count = ARRARY_LEN(blkdev_tests),
};
