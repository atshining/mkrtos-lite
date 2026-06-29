/**
 * @file test_mkfs.c
 * @brief 文件系统格式化接口测试
 *
 * 通过 VFS mk_vfs_fs_ops_t.format 回调测试格式化功能，
 * 不涉及 shell 命令层，只测 API 接口。
 */
#include <test.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_BLKDEV) && IS_ENABLED(CONFIG_VFS_LITTLEFS)

#include <vfs.h>
#include <blkdev.h>
#include <string.h>
#include <kmem.h>
#include <littlefs_vfs.h>

/* ================================================================
 * 测试辅助：Mock RAM 块设备
 * ================================================================ */

#define MOCK_BLOCK_SIZE  CONFIG_VFS_LITTLEFS_BLOCK_SIZE
#define MOCK_BLOCK_COUNT CONFIG_VFS_LITTLEFS_BLOCK_COUNT
#define MOCK_TOTAL_SIZE  (MOCK_BLOCK_SIZE * MOCK_BLOCK_COUNT)

/* 动态分配避免占用大量 BSS */
static uint8_t *mock_storage;

static void mock_reset(void)
{
    memset(mock_storage, 0xFF, MOCK_TOTAL_SIZE);
}

static int mock_read(void *priv, uint32_t block, uint32_t off,
                     void *buf, uint32_t size)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT || off + size > MOCK_BLOCK_SIZE)
        return -1;
    memcpy(buf, mock_storage + block * MOCK_BLOCK_SIZE + off, size);
    return 0;
}

static int mock_write(void *priv, uint32_t block, uint32_t off,
                      const void *buf, uint32_t size)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT || off + size > MOCK_BLOCK_SIZE)
        return -1;
    memcpy(mock_storage + block * MOCK_BLOCK_SIZE + off, buf, size);
    return 0;
}

static int mock_erase(void *priv, uint32_t block)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT)
        return -1;
    memset(mock_storage + block * MOCK_BLOCK_SIZE, 0xFF, MOCK_BLOCK_SIZE);
    return 0;
}

static int mock_sync(void *priv)
{
    (void)priv;
    return 0;
}

static int mock_ioctl(void *priv, int cmd, void *arg)
{
    (void)priv; (void)cmd; (void)arg;
    return 0;
}

static const mk_blkdev_ops_t mock_blk_ops = {
    .read  = mock_read,
    .write = mock_write,
    .erase = mock_erase,
    .sync  = mock_sync,
    .ioctl = mock_ioctl,
};

static mk_blkdev_t test_blk = {
    .name        = "testfmt0",
    .priv        = NULL,
    .ops         = &mock_blk_ops,
    .block_size  = MOCK_BLOCK_SIZE,
    .block_count = MOCK_BLOCK_COUNT,
    .read_size   = 1,
    .write_size  = 1,
};

/* ================================================================
 * 辅助函数
 * ================================================================ */

static void ensure_device_registered(void)
{
    static int registered = 0;

    /* mock_storage 可能已被上轮测试释放，需重新分配 */
    if (!mock_storage)
    {
        mock_storage = mk_kmem_alloc(MOCK_TOTAL_SIZE);
    }
    mock_reset();

    if (!registered)
    {
        mk_blkdev_register(&test_blk);
        registered = 1;
    }
}

static int do_format(const char *devname, int argc, char *argv[])
{
    mk_vfs_type_t *type = mk_vfs_find_fs_type("littlefs");
    if (!type || !type->ops || !type->ops->format)
        return -1;
    return type->ops->format(NULL, devname, argc, argv);
}

#define FMT_MNT_PATH "/testfmt_mnt"

/* ================================================================
 * 测试用例 1：基本格式化
 * ================================================================ */

static int test_format_littlefs(void)
{
    ensure_device_registered();
    mock_reset();

    int ret = do_format("testfmt0", 0, NULL);
    TEST_ASSERT(ret == 0, "littlefs format should succeed");

    return 0;
}

/* ================================================================
 * 测试用例 2：直接通过 mount_ext 格式化并挂载（内部自动 format）
 * ================================================================ */

static int test_format_then_mount(void)
{
    ensure_device_registered();
    mock_reset();

    /* mk_vfs_mount_ext 在 lfs_mount 失败时自动调用 lfs_format */
    mk_vfs_mkdir(FMT_MNT_PATH);
    int ret = mk_vfs_mount_ext(FMT_MNT_PATH, "littlefs", "testfmt0", 0);
    TEST_ASSERT(ret == 0, "mk_vfs_mount_ext should auto-format and mount");

    int fd = mk_vfs_open(FMT_MNT_PATH "/hello.txt", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "mk_vfs_open for write should succeed");

    const char *msg = "Hello from formatted filesystem!";
    ssize_t n = mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    TEST_ASSERT(n == (ssize_t)strlen(msg), "mk_vfs_write should write all bytes");
    mk_vfs_close(fd);

    fd = mk_vfs_open(FMT_MNT_PATH "/hello.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "mk_vfs_open for read should succeed");

    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    n = mk_vfs_read(fd, buf, sizeof(buf) - 1);
    TEST_ASSERT(n > 0, "mk_vfs_read should return data");
    TEST_ASSERT(strcmp((char *)buf, msg) == 0,
                "read data should match written data");
    mk_vfs_close(fd);

    ret = mk_littlefs_destroy_mount(FMT_MNT_PATH);
    TEST_ASSERT(ret == 0, "mk_littlefs_destroy_mount should succeed");

    return 0;
}

/* ================================================================
 * 测试用例 3：通过 ops.format 显式格式化后，再 mount_ext 挂载
 * ================================================================ */

static int test_format_reformat(void)
{
    ensure_device_registered();
    mock_reset();

    int ret = do_format("testfmt0", 0, NULL);
    TEST_ASSERT(ret == 0, "first format should succeed");

    ret = mk_vfs_mount_ext(FMT_MNT_PATH, "littlefs", "testfmt0", 0);
    TEST_ASSERT(ret == 0, "mount should succeed after format");

    int fd = mk_vfs_open(FMT_MNT_PATH "/reformatted.txt", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "file create should succeed");
    const char *msg = "reformatted!";
    mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    mk_vfs_close(fd);

    mk_littlefs_destroy_mount(FMT_MNT_PATH);
    return 0;
}

/* ================================================================
 * 测试用例 4：错误 — 不存在的设备
 * ================================================================ */

static int test_format_bad_device(void)
{
    int ret = do_format("ghost_device", 0, NULL);
    TEST_ASSERT(ret < 0, "format with nonexistent device should fail");

    /*
     * 最后一个测试，释放 mock storage。
     * 设备本身（test_blk）保留在全局链表中，下次运行 ensure_device_registered
     * 会重新分配 mock_storage 并仅做 reset，不重复注册设备。
     */
    if (mock_storage)
    {
        mk_kmem_free(mock_storage);
        mock_storage = NULL;
    }

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t mkfs_tests[] = {
    {"format_littlefs",       test_format_littlefs},
    {"format_then_mount",     test_format_then_mount},
    {"format_reformat",       test_format_reformat},
    {"format_bad_device",     test_format_bad_device},
};

test_suite_t mkfs_test_suite = {
    .name  = "mkfs",
    .tests = mkfs_tests,
    .count = ARRARY_LEN(mkfs_tests),
};

#endif /* CONFIG_VFS && CONFIG_BLKDEV && CONFIG_VFS_LITTLEFS */
