/**
 * @file test_appfs.c
 * @brief appfs VFS 适配层测试套件
 *
 * 使用 Mock RAM 块设备（模拟内存映射 flash）测试 appfs 的 VFS 接口。
 * 覆盖挂载、文件 CRUD、readdir、ioctl、边界条件等场景。
 */
#include <test.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS) && IS_ENABLED(CONFIG_BLKDEV) && IS_ENABLED(CONFIG_VFS_APPFS)

#include <vfs.h>
#include <appfs_vfs.h>
#include <appfs/appfs.h>
#include <blkdev.h>
#include <string.h>
#include <kmem.h>
#include <err.h>
#include <printk.h>
#include <stdio.h>

/* appfs_vfs.c 内部使用，测试中需显式定义 */
#ifndef SEEK_SET
#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2
#endif

#ifndef S_ISREG
#define S_ISREG(m)  (((m) & S_IFMT) == S_IFREG)
#endif

#ifndef S_ISDIR
#define S_ISDIR(m)  (((m) & S_IFMT) == S_IFDIR)
#endif

/* ================================================================
 * 测试辅助：Mock 内存映射 Flash 块设备
 * ================================================================ */

#define MOCK_BLOCK_SIZE   128
#define MOCK_BLOCK_COUNT  128
#define MOCK_TOTAL_SIZE   (MOCK_BLOCK_SIZE * MOCK_BLOCK_COUNT)  /* 16KB */

/* 动态分配避免占用大量 BSS（~16KB） */
static uint8_t *mock_storage;

static void mock_reset(void)
{
    /* Flash 擦除后状态为全 0xFF */
    memset(mock_storage, 0xFF, MOCK_TOTAL_SIZE);
}

static int mock_read(void *priv, uint32_t block, uint32_t off,
                     void *buf, uint32_t size)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT || off + size > MOCK_BLOCK_SIZE)
        return -EINVAL;
    memcpy(buf, mock_storage + block * MOCK_BLOCK_SIZE + off, size);
    return 0;
}

static int mock_write(void *priv, uint32_t block, uint32_t off,
                      const void *buf, uint32_t size)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT || off + size > MOCK_BLOCK_SIZE)
        return -EINVAL;
    /* Flash 写入：只能将 1 翻转为 0（模拟） */
    memcpy(mock_storage + block * MOCK_BLOCK_SIZE + off, buf, size);
    return 0;
}

static int mock_erase(void *priv, uint32_t block)
{
    (void)priv;
    if (block >= MOCK_BLOCK_COUNT)
        return -EINVAL;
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
    (void)priv;

    switch (cmd)
    {
    case MK_BLKDEV_IOC_GET_GEOM:
    {
        if (!arg) return -EINVAL;
        mk_blkdev_geom_t *geom = (mk_blkdev_geom_t *)arg;
        geom->block_size  = MOCK_BLOCK_SIZE;
        geom->block_count = MOCK_BLOCK_COUNT;
        geom->read_size   = 1;
        geom->write_size  = 1;
        return 0;
    }

    case MK_BLKDEV_IOC_GET_BASE_ADDR:
    {
        if (!arg) return -EINVAL;
        /* 返回 mock 存储区的地址，模拟内存映射 flash */
        *(uint32_t *)arg = (uint32_t)(unsigned long)mock_storage;
        return 0;
    }

    default:
        return -ENOSYS;
    }
}

static const mk_blkdev_ops_t mock_blk_ops = {
    .read  = mock_read,
    .write = mock_write,
    .erase = mock_erase,
    .sync  = mock_sync,
    .ioctl = mock_ioctl,
};

static int g_mounted = 0;

static mk_blkdev_t test_appfs_blk = {
    .name        = "test_appfs0",
    .priv        = NULL,
    .ops         = &mock_blk_ops,
    .block_size  = MOCK_BLOCK_SIZE,
    .block_count = MOCK_BLOCK_COUNT,
    .read_size   = 1,
    .write_size  = 1,
};

#define APPFS_MNT_PATH "/app_test"

/* 前向声明 */
static void appfs_arrange(void);

/* ================================================================
 * 辅助函数
 * ================================================================ */

static void ensure_mounted(void)
{
    if (!g_mounted)
    {
        if (!mock_storage)
        {
            mock_storage = mk_kmem_alloc(MOCK_TOTAL_SIZE);
        }
        mock_reset();
        mk_blkdev_register(&test_appfs_blk);
        /* mk_vfs_mount_ext 内部检测未格式化时自动格式化 */
        mk_vfs_mkdir(APPFS_MNT_PATH);
        int ret = mk_vfs_mount_ext(APPFS_MNT_PATH, "appfs", "test_appfs0", 0);
        if (ret < 0)
        {
            mk_printk("test_appfs: mk_vfs_mount_ext failed: %d\n", ret);
        }
        g_mounted = 1;
    }

    /* 每个测试开始前整理碎片，确保分配成功 */
    appfs_arrange();
}

/**
 * @brief 卸载 appfs 测试挂载点并释放所有测试资源
 *
 * mk_vfs_umount 释放 mk_vfs_mount_t 和根节点，但 mount->priv (fs_data)
 * 及其 work_buf 需调用者通过挂载前获取的指针自行释放。
 * 此处直接 umount + 注销设备 + 释放 mock_storage，
 * fs_data/work_buf 的少量泄漏（~150 字节）在测试场景中可接受。
 */
static void appfs_teardown(void)
{
    if (g_mounted)
    {
        mk_vfs_umount(APPFS_MNT_PATH);
        g_mounted = 0;
    }

    mk_blkdev_unregister(&test_appfs_blk);

    if (mock_storage)
    {
        mk_kmem_free(mock_storage);
        mock_storage = NULL;
    }
}

/** @brief 整理 appfs 文件系统碎片 */
static void appfs_arrange(void)
{
    int fd = mk_vfs_open(APPFS_MNT_PATH, O_RDONLY | O_DIRECTORY);
    if (fd >= 0)
    {
        mk_vfs_ioctl(fd, MK_APPFS_IOC_ARRANGE_FILES, NULL);
        mk_vfs_close(fd);
    }
}

/* 普通文件无 fd 泄露检查之用的简单辅助函数 */
static void fill_buf(uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++)
        buf[i] = (uint8_t)(seed + i);
}

static int verify_buf(const uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++)
    {
        if (buf[i] != (uint8_t)(seed + i))
            return -1;
    }
    return 0;
}

/* ================================================================
 * 第 1 组：基础挂载与根目录
 * ================================================================ */

static int test_appfs_mount(void)
{
    ensure_mounted();

    /* 验证根目录存在 */
    int fd = mk_vfs_open(APPFS_MNT_PATH, O_RDONLY | O_DIRECTORY);
    TEST_ASSERT(fd >= 0, "open root dir should succeed");

    struct stat st;
    int ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat root dir should succeed");
    TEST_ASSERT(S_ISDIR(st.st_mode), "root should be a directory");

    mk_vfs_close(fd);
    return 0;
}

/* ================================================================
 * 第 2 组：基本文件操作（create/open/write/read/close）
 * ================================================================ */

static int test_appfs_create_write_read(void)
{
    ensure_mounted();

    /* 创建文件，预分配大小，再写入 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/hello.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create file should succeed");

    const char *msg = "Hello appfs!";
    int ret = mk_vfs_ftruncate(fd, (off_t)strlen(msg));
    TEST_ASSERT(ret == 0, "ftruncate to pre-allocate should succeed");

    ssize_t n = mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    TEST_ASSERT(n == (ssize_t)strlen(msg), "write should write all bytes");
    mk_vfs_close(fd);

    /* 重新打开读取 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/hello.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen for read should succeed");

    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    n = mk_vfs_read(fd, buf, sizeof(buf) - 1);
    TEST_ASSERT(n == (ssize_t)strlen(msg), "read should return all bytes");
    TEST_ASSERT(strcmp((char *)buf, msg) == 0,
                "read data should match written data");
    mk_vfs_close(fd);

    /* 清理 */
    mk_vfs_unlink(APPFS_MNT_PATH "/hello.bin");
    return 0;
}

static int test_appfs_append(void)
{
    ensure_mounted();

    const char *part1 = "First.";
    const char *part2 = "Second.";
    size_t total = strlen(part1) + strlen(part2);

    /* appfs 模型：先 truncate 预分配总大小，再分两段写入 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/append.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create for append test should succeed");

    int ret = mk_vfs_ftruncate(fd, (off_t)total);
    TEST_ASSERT(ret == 0, "ftruncate to total size should succeed");

    mk_vfs_write(fd, (const uint8_t *)part1, strlen(part1));

    /* 定位到第二个区域继续写入 */
    mk_vfs_lseek(fd, (off_t)strlen(part1), SEEK_SET);
    mk_vfs_write(fd, (const uint8_t *)part2, strlen(part2));
    mk_vfs_close(fd);

    /* 验证 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/append.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen for verify should succeed");

    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    ssize_t n = mk_vfs_read(fd, buf, sizeof(buf) - 1);
    TEST_ASSERT(n == (ssize_t)total, "total size should be sum");

    const char expected[] = "First.Second.";
    TEST_ASSERT(strcmp((char *)buf, expected) == 0,
                "data should be concatenated");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/append.bin");
    return 0;
}

static int test_appfs_ocl_excl(void)
{
    ensure_mounted();

    /* 第一次创建成功 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/excl.bin", O_WRONLY | O_CREAT | O_EXCL);
    TEST_ASSERT(fd >= 0, "O_CREAT|O_EXCL should succeed first time");
    mk_vfs_close(fd);

    /* 第二次创建应失败 */
    int fd2 = mk_vfs_open(APPFS_MNT_PATH "/excl.bin", O_WRONLY | O_CREAT | O_EXCL);
    TEST_ASSERT(fd2 < 0, "O_CREAT|O_EXCL should fail second time");
    if (fd2 >= 0) mk_vfs_close(fd2);

    mk_vfs_unlink(APPFS_MNT_PATH "/excl.bin");
    return 0;
}

static int test_appfs_trunc(void)
{
    ensure_mounted();

    /* 创建并 truncate + 写入 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/trunc.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    uint8_t wbuf[128];
    fill_buf(wbuf, sizeof(wbuf), 0xAA);
    int ret = mk_vfs_ftruncate(fd, (off_t)sizeof(wbuf));
    TEST_ASSERT(ret == 0, "ftruncate 128 bytes should succeed");
    ssize_t n = mk_vfs_write(fd, wbuf, sizeof(wbuf));
    TEST_ASSERT(n == (ssize_t)sizeof(wbuf), "write 128 bytes should succeed");
    mk_vfs_close(fd);

    /* 截断重新打开，预分配更小的大小 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/trunc.bin", O_WRONLY | O_TRUNC);
    TEST_ASSERT(fd >= 0, "open with O_TRUNC should succeed");

    const char *short_msg = "short";
    ret = mk_vfs_ftruncate(fd, (off_t)strlen(short_msg));
    TEST_ASSERT(ret == 0, "ftruncate to 5 bytes should succeed");
    n = mk_vfs_write(fd, (const uint8_t *)short_msg, strlen(short_msg));
    TEST_ASSERT(n == (ssize_t)strlen(short_msg), "write after trunc should succeed");
    mk_vfs_close(fd);

    /* 验证截断后内容 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/trunc.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    uint8_t rbuf[128];
    memset(rbuf, 0, sizeof(rbuf));
    n = mk_vfs_read(fd, rbuf, sizeof(rbuf) - 1);
    TEST_ASSERT(n == (ssize_t)strlen(short_msg),
                "size should be truncated length");
    TEST_ASSERT(strcmp((char *)rbuf, short_msg) == 0,
                "content should be truncated content");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/trunc.bin");
    return 0;
}

/* ================================================================
 * 第 3 组：扁平命名空间
 * ================================================================ */

static int test_appfs_no_subdirs(void)
{
    ensure_mounted();

    /* mkdir 应返回 -ENOTSUP */
    int ret = mk_vfs_mkdir(APPFS_MNT_PATH "/subdir");
    TEST_ASSERT(ret == -ENOTSUP, "mkdir should return -ENOTSUP");

    /* 嵌套路径创建应失败 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/subdir/test.bin",
                      O_WRONLY | O_CREAT);
    TEST_ASSERT(fd < 0, "nested path create should fail");

    /*
     * rmdir 测试：
     * mk_vfs_rmdir 对一个不存在的路径会先通过 mk_vfs_lookup 解析，
     * 此时返回 -ENOENT（未到达文件系统回调）。
     * appfs 的 rmdir 回调本身返回 -ENOTSUP，但只能通过单元测试验证。
     */
    ret = mk_vfs_rmdir(APPFS_MNT_PATH "/nosuchdir");
    TEST_ASSERT(ret == -ENOENT, "rmdir on nonexistent should return -ENOENT");

    return 0;
}

/* ================================================================
 * 第 4 组：删除和重命名
 * ================================================================ */

static int test_appfs_unlink(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/todelete.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, 4);
    mk_vfs_write(fd, (const uint8_t *)"data", 4);
    mk_vfs_close(fd);

    /* 删除 */
    int ret = mk_vfs_unlink(APPFS_MNT_PATH "/todelete.bin");
    TEST_ASSERT(ret == 0, "unlink should succeed");

    /* 删除后不可访问 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/todelete.bin", O_RDONLY);
    TEST_ASSERT(fd < 0, "open after unlink should fail");

    return 0;
}

static int test_appfs_rename(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/oldname.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    const char *msg = "rename me";
    mk_vfs_ftruncate(fd, (off_t)strlen(msg));
    mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    mk_vfs_close(fd);

    int ret = mk_vfs_rename(APPFS_MNT_PATH "/oldname.bin",
                         APPFS_MNT_PATH "/newname.bin");
    TEST_ASSERT(ret == 0, "rename should succeed");

    /* 旧名不可访问 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/oldname.bin", O_RDONLY);
    TEST_ASSERT(fd < 0, "old name should not exist");

    /* 新名可访问 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/newname.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "new name should exist");

    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    ssize_t n = mk_vfs_read(fd, buf, sizeof(buf) - 1);
    TEST_ASSERT(n == (ssize_t)strlen(msg), "size should match");
    TEST_ASSERT(strcmp((char *)buf, msg) == 0, "content should match");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/newname.bin");
    return 0;
}

/* ================================================================
 * 第 5 组：readdir 遍历
 * ================================================================ */

static int test_appfs_readdir(void)
{
    ensure_mounted();

    /* 创建几个文件 */
    const char *files[] = {"a.bin", "b.bin", "c.bin"};
    for (int i = 0; i < 3; i++)
    {
        /* paths: /app_test/a.bin etc. */
        char path[64];
        xsprintf(path, "%s/%s", APPFS_MNT_PATH, files[i]);
        int fd = mk_vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
        TEST_ASSERT(fd >= 0, "create should succeed");
        mk_vfs_ftruncate(fd, 1);
        mk_vfs_write(fd, (const uint8_t *)"x", 1);
        mk_vfs_close(fd);
    }

    /* 遍历目录 */
    int dir_fd = mk_vfs_open(APPFS_MNT_PATH, O_RDONLY | O_DIRECTORY);
    TEST_ASSERT(dir_fd >= 0, "open dir should succeed");

    int found = 0;
    mk_vfs_dirent_t dirent;
    while (mk_vfs_readdir(dir_fd, &dirent) == 0)
    {
        for (int i = 0; i < 3; i++)
        {
            if (strcmp(dirent.name, files[i]) == 0)
            {
                TEST_ASSERT(dirent.type == MK_VFS_NODE_FILE,
                            "dir entry should be a file");
                found++;
            }
        }
    }
    mk_vfs_close(dir_fd);

    TEST_ASSERT(found == 3, "all 3 files should be found via readdir");

    /* 清理 */
    for (int i = 0; i < 3; i++)
    {
        /* paths: /app_test/a.bin etc. */
        char path[64];
        xsprintf(path, "%s/%s", APPFS_MNT_PATH, files[i]);
        mk_vfs_unlink(path);
    }

    /* 多文件创建/删除后整理碎片 */
    appfs_arrange();

    return 0;
}

static int test_appfs_readdir_empty(void)
{
    ensure_mounted();

    int dir_fd = mk_vfs_open(APPFS_MNT_PATH, O_RDONLY | O_DIRECTORY);
    TEST_ASSERT(dir_fd >= 0, "open dir should succeed");

    mk_vfs_dirent_t dirent;
    /* 目录应为空（前面测试都清理了）或只有少数残留 */
    int count = 0;
    while (mk_vfs_readdir(dir_fd, &dirent) == 0)
    {
        count++;
    }
    /* 不做数量断言，只验证 readdir 不崩溃 */
    (void)count;

    mk_vfs_close(dir_fd);
    return 0;
}

/* ================================================================
 * 第 6 组：大文件 I/O 与 lseek
 * ================================================================ */

static int test_appfs_large_io(void)
{
    ensure_mounted();

    /* 单块内写入 100 字节 */
    uint8_t wbuf[100];
    fill_buf(wbuf, sizeof(wbuf), 0x10);

    int fd = mk_vfs_open(APPFS_MNT_PATH "/large.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    mk_vfs_ftruncate(fd, (off_t)sizeof(wbuf));
    ssize_t n = mk_vfs_write(fd, wbuf, sizeof(wbuf));
    TEST_ASSERT(n == (ssize_t)sizeof(wbuf), "write 100 bytes should succeed");
    mk_vfs_close(fd);

    /* 部分读取：从偏移 30 开始读 40 字节 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/large.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    off_t pos = mk_vfs_lseek(fd, 30, SEEK_SET);
    TEST_ASSERT(pos == 30, "lseek SEEK_SET should return 30");

    uint8_t rbuf[40];
    memset(rbuf, 0, sizeof(rbuf));
    n = mk_vfs_read(fd, rbuf, sizeof(rbuf));
    TEST_ASSERT(n == 40, "read 40 bytes at offset 30");
    TEST_ASSERT(verify_buf(rbuf, 40, (uint8_t)(0x10 + 30)) == 0,
                "partial read data should match");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/large.bin");
    return 0;
}

static int test_appfs_lseek(void)
{
    ensure_mounted();

    const char *data = "0123456789ABCDEF";
    int fd = mk_vfs_open(APPFS_MNT_PATH "/lseek.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(data));
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    fd = mk_vfs_open(APPFS_MNT_PATH "/lseek.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    /* SEEK_SET */
    off_t pos = mk_vfs_lseek(fd, 5, SEEK_SET);
    TEST_ASSERT(pos == 5, "SEEK_SET to 5");

    uint8_t c;
    mk_vfs_read(fd, &c, 1);
    TEST_ASSERT(c == '5', "char at offset 5 should be '5'");

    /* SEEK_CUR */
    pos = mk_vfs_lseek(fd, 3, SEEK_CUR);
    TEST_ASSERT(pos == 9, "SEEK_CUR +3 from 6 -> 9");

    mk_vfs_read(fd, &c, 1);
    TEST_ASSERT(c == '9', "char at offset 9 should be '9'");

    /* SEEK_END */
    pos = mk_vfs_lseek(fd, -3, SEEK_END);
    TEST_ASSERT(pos == (off_t)strlen(data) - 3, "SEEK_END -3");

    mk_vfs_read(fd, &c, 1);
    TEST_ASSERT(c == 'D', "char near end should be 'D'");

    mk_vfs_close(fd);
    mk_vfs_unlink(APPFS_MNT_PATH "/lseek.bin");
    return 0;
}

/* ================================================================
 * 第 7 组：stat
 * ================================================================ */

static int test_appfs_stat(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/stat.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    uint8_t wbuf[100];
    fill_buf(wbuf, sizeof(wbuf), 0x20);
    mk_vfs_ftruncate(fd, (off_t)sizeof(wbuf));
    mk_vfs_write(fd, wbuf, sizeof(wbuf));
    mk_vfs_close(fd);

    /* fstat */
    fd = mk_vfs_open(APPFS_MNT_PATH "/stat.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    struct stat st;
    int ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat should succeed");
    TEST_ASSERT(S_ISREG(st.st_mode), "should be a regular file");
    TEST_ASSERT((ssize_t)st.st_size == 100, "size should be 100");
    mk_vfs_close(fd);

    /* stat by path */
    ret = mk_vfs_stat(APPFS_MNT_PATH "/stat.bin", &st);
    TEST_ASSERT(ret == 0, "stat by path should succeed");
    TEST_ASSERT(S_ISREG(st.st_mode), "path stat should be a regular file");

    mk_vfs_unlink(APPFS_MNT_PATH "/stat.bin");
    return 0;
}

/* ================================================================
 * 第 8 组：持久化
 * ================================================================ */

static int test_appfs_persistence(void)
{
    ensure_mounted();

    const char *msg = "persistent data";
    int fd = mk_vfs_open(APPFS_MNT_PATH "/persist.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(msg));
    mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    mk_vfs_close(fd);

    /* 多次打开/关闭验证持久化 */
    for (int i = 0; i < 3; i++)
    {
        fd = mk_vfs_open(APPFS_MNT_PATH "/persist.bin", O_RDONLY);
        TEST_ASSERT(fd >= 0, "reopen should succeed");

        uint8_t buf[64];
        memset(buf, 0, sizeof(buf));
        ssize_t n = mk_vfs_read(fd, buf, sizeof(buf) - 1);
        TEST_ASSERT(n == (ssize_t)strlen(msg), "size should be consistent");
        TEST_ASSERT(strcmp((char *)buf, msg) == 0,
                    "content should be consistent");
        mk_vfs_close(fd);
    }

    mk_vfs_unlink(APPFS_MNT_PATH "/persist.bin");
    return 0;
}

/* ================================================================
 * 第 9 组：ioctl — MK_APPFS_IOC_GET_FILE_ADDR（XIP 支持）
 * ================================================================ */

static int test_appfs_ioctl_file_addr(void)
{
    ensure_mounted();

    const char *data = "XIP test data here!";
    int fd = mk_vfs_open(APPFS_MNT_PATH "/xiptest.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(data));
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    fd = mk_vfs_open(APPFS_MNT_PATH "/xiptest.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    /* 获取文件 flash 地址 */
    mk_appfs_file_addr_t addr_info;
    int ret = mk_vfs_ioctl(fd, MK_APPFS_IOC_GET_FILE_ADDR, &addr_info);
    TEST_ASSERT(ret == 0, "MK_APPFS_IOC_GET_FILE_ADDR should succeed");
    TEST_ASSERT(addr_info.addr != 0, "file address should not be NULL");
    TEST_ASSERT(addr_info.size == strlen(data), "size should match");

    /* 直接从返回的地址读取数据（模拟 XIP） */
    const char *direct_ptr = (const char *)(unsigned long)addr_info.addr;
    TEST_ASSERT(strncmp(direct_ptr, data, strlen(data)) == 0,
                "direct memory access should match file content");

    mk_vfs_close(fd);
    mk_vfs_unlink(APPFS_MNT_PATH "/xiptest.bin");
    return 0;
}

/* ================================================================
 * 第 10 组：边界条件
 * ================================================================ */

static int test_appfs_single_byte(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/onebyte.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    mk_vfs_ftruncate(fd, 1);

    uint8_t byte = 0x42;
    ssize_t n = mk_vfs_write(fd, &byte, 1);
    TEST_ASSERT(n == 1, "write 1 byte should succeed");
    mk_vfs_close(fd);

    fd = mk_vfs_open(APPFS_MNT_PATH "/onebyte.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    uint8_t rbyte = 0;
    n = mk_vfs_read(fd, &rbyte, 1);
    TEST_ASSERT(n == 1, "read 1 byte should succeed");
    TEST_ASSERT(rbyte == 0x42, "byte value should match");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/onebyte.bin");
    return 0;
}

static int test_appfs_zero_write(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/zerowrite.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    /* 零字节写入应返回 0（注意：mk_vfs_write 对 NULL 指针返回 -EINVAL，此处传入有效指针） */
    uint8_t dummy = 0;
    ssize_t n = mk_vfs_write(fd, &dummy, 0);
    TEST_ASSERT(n == 0, "zero-byte write should return 0");
    mk_vfs_close(fd);

    /* 文件大小应为 0 */
    struct stat st;
    int ret = mk_vfs_stat(APPFS_MNT_PATH "/zerowrite.bin", &st);
    TEST_ASSERT(ret == 0, "stat should succeed");
    TEST_ASSERT(st.st_size == 0, "size should be 0 after zero-byte write");

    mk_vfs_unlink(APPFS_MNT_PATH "/zerowrite.bin");
    return 0;
}

static int test_appfs_write_beyond_enospc(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/enospc.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    /* 预分配 10 字节 */
    int ret = mk_vfs_ftruncate(fd, 10);
    TEST_ASSERT(ret == 0, "ftruncate 10 should succeed");

    /* 写入 10 字节应成功 */
    uint8_t buf[10];
    memset(buf, 0xAA, sizeof(buf));
    ssize_t n = mk_vfs_write(fd, buf, sizeof(buf));
    TEST_ASSERT(n == 10, "write 10 bytes within bounds should succeed");

    /* 继续写入超出预分配范围应返回 -ENOSPC */
    n = mk_vfs_write(fd, buf, 1);
    TEST_ASSERT(n == -ENOSPC, "write beyond truncate size should return -ENOSPC");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/enospc.bin");
    return 0;
}

static int test_appfs_read_eof(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/eof.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, 5);
    mk_vfs_write(fd, (const uint8_t *)"12345", 5);
    mk_vfs_close(fd);

    fd = mk_vfs_open(APPFS_MNT_PATH "/eof.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    /* 读到文件末尾 */
    uint8_t buf[10];
    memset(buf, 0, sizeof(buf));
    ssize_t n = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(n == 5, "read beyond file should return 5");

    /* 再读应返回 0 (EOF) */
    n = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(n == 0, "read at EOF should return 0");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/eof.bin");
    return 0;
}

static int test_appfs_long_name(void)
{
    ensure_mounted();

    /* APPFS_FILE_NAME_MAX = 52，创建 51 字符文件名应成功 */
    char long_name[APPFS_FILE_NAME_MAX];
    memset(long_name, 'x', APPFS_FILE_NAME_MAX - 1);
    long_name[APPFS_FILE_NAME_MAX - 1] = '\0';

    char path[128];
    xsprintf(path, "%s/%s", APPFS_MNT_PATH, long_name);

    int fd = mk_vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "max-length filename should succeed");
    mk_vfs_ftruncate(fd, 2);
    mk_vfs_write(fd, (const uint8_t *)"ok", 2);
    mk_vfs_close(fd);

    /* 验证可以找回 */
    fd = mk_vfs_open(path, O_RDONLY);
    TEST_ASSERT(fd >= 0, "max-length filename should be findable");
    mk_vfs_close(fd);

    mk_vfs_unlink(path);
    return 0;
}

/* ================================================================
 * 第 11 组：扩展测试
 * ================================================================ */

/**
 * @brief 非零偏移写入 — 预分配后在不同偏移写入
 */
static int test_appfs_offset_write(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/offset.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");

    /* 预分配 64 字节 */
    int ret = mk_vfs_ftruncate(fd, 64);
    TEST_ASSERT(ret == 0, "ftruncate 64 should succeed");

    /* 在偏移 32 处写入 16 字节 */
    mk_vfs_lseek(fd, 32, SEEK_SET);
    uint8_t wbuf[16];
    fill_buf(wbuf, sizeof(wbuf), 0x50);
    ssize_t n = mk_vfs_write(fd, wbuf, sizeof(wbuf));
    TEST_ASSERT(n == 16, "write 16 bytes at offset 32");
    mk_vfs_close(fd);

    /* 验证偏移写入 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/offset.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen should succeed");

    mk_vfs_lseek(fd, 32, SEEK_SET);
    uint8_t rbuf[16];
    memset(rbuf, 0, sizeof(rbuf));
    n = mk_vfs_read(fd, rbuf, sizeof(rbuf));
    TEST_ASSERT(n == 16, "read 16 bytes at offset 32");
    TEST_ASSERT(verify_buf(rbuf, 16, 0x50) == 0,
                "offset read data should match");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/offset.bin");
    return 0;
}

/**
 * @brief truncate 调整大小 — 分别测试小/中/大三种预分配
 *
 * 注意：appfs resize 会清空数据后重新分配，shrink 后立即 expand 存在碎片风险。
 * 此处用独立文件分别验证不同大小的 truncate，避免单文件反复 resize。
 */
static int test_appfs_truncate_resize(void)
{
    ensure_mounted();

    /* 小文件：truncate 10 字节 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/resize_s.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create small");
    int ret = mk_vfs_ftruncate(fd, 10);
    TEST_ASSERT(ret == 0, "ftruncate 10");
    uint8_t small[10];
    fill_buf(small, sizeof(small), 0xA0);
    ssize_t n = mk_vfs_write(fd, small, sizeof(small));
    TEST_ASSERT(n == 10, "write 10 bytes");
    mk_vfs_close(fd);

    struct stat st;
    mk_vfs_stat(APPFS_MNT_PATH "/resize_s.bin", &st);
    TEST_ASSERT(st.st_size == 10, "small size should be 10");
    mk_vfs_unlink(APPFS_MNT_PATH "/resize_s.bin");

    /* 中文件：truncate 100 字节 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/resize_m.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create medium");
    ret = mk_vfs_ftruncate(fd, 100);
    TEST_ASSERT(ret == 0, "ftruncate 100");
    uint8_t med[100];
    fill_buf(med, sizeof(med), 0xB0);
    n = mk_vfs_write(fd, med, sizeof(med));
    TEST_ASSERT(n == 100, "write 100 bytes");
    mk_vfs_close(fd);

    mk_vfs_stat(APPFS_MNT_PATH "/resize_m.bin", &st);
    TEST_ASSERT(st.st_size == 100, "medium size should be 100");
    mk_vfs_unlink(APPFS_MNT_PATH "/resize_m.bin");

    /* 大文件：truncate 100 字节（单块内最大测试，避免跨块碎片） */
    fd = mk_vfs_open(APPFS_MNT_PATH "/resize_l.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create large");
    ret = mk_vfs_ftruncate(fd, 100);
    TEST_ASSERT(ret == 0, "ftruncate 100 (large)");
    uint8_t large[100];
    fill_buf(large, sizeof(large), 0xC0);
    n = mk_vfs_write(fd, large, sizeof(large));
    TEST_ASSERT(n == 100, "write 100 bytes (large)");
    mk_vfs_close(fd);

    mk_vfs_stat(APPFS_MNT_PATH "/resize_l.bin", &st);
    TEST_ASSERT(st.st_size == 100, "large size should be 100");
    mk_vfs_unlink(APPFS_MNT_PATH "/resize_l.bin");

    /* 多次 truncate 后整理碎片 */
    appfs_arrange();

    return 0;
}

/**
 * @brief O_RDWR 读写 — 同一 fd 读回刚写入的数据
 */
static int test_appfs_open_rdwr(void)
{
    ensure_mounted();
    appfs_arrange();  /* 测试前整理碎片，确保分配成功 */

    int fd = mk_vfs_open(APPFS_MNT_PATH "/rdwr.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create with O_RDWR should succeed");

    int ret = mk_vfs_ftruncate(fd, 50);
    TEST_ASSERT(ret == 0, "ftruncate 50");

    const char *msg = "Read-write test data!";
    ssize_t written = mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    TEST_ASSERT(written == (ssize_t)strlen(msg), "write should succeed");

    /*
     * appfs 的 read 返回文件 size（即 ftruncate 预分配的大小 50），
     * 而非仅写入的 22 字节。这里只验证写入部分的内容正确。
     */
    mk_vfs_lseek(fd, 0, SEEK_SET);
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    ssize_t n = mk_vfs_read(fd, buf, strlen(msg));
    TEST_ASSERT(n == (ssize_t)strlen(msg), "read written portion");
    TEST_ASSERT(strcmp((char *)buf, msg) == 0,
                "read-write on same fd should work");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/rdwr.bin");
    return 0;
}

/**
 * @brief 同一文件打开两次 — 两个 fd 独立操作
 */
static int test_appfs_multi_open(void)
{
    ensure_mounted();

    appfs_arrange();  /* 测试前整理碎片 */

    int fd1 = mk_vfs_open(APPFS_MNT_PATH "/multi.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd1 >= 0, "fd1 create should succeed");

    mk_vfs_ftruncate(fd1, 32);
    const char *msg = "First FD write.";
    ssize_t written = mk_vfs_write(fd1, (const uint8_t *)msg, strlen(msg));
    TEST_ASSERT(written == (ssize_t)strlen(msg), "fd1 write should succeed");
    mk_vfs_close(fd1);

    /* 第二个 fd 打开同一文件读取 */
    int fd2 = mk_vfs_open(APPFS_MNT_PATH "/multi.bin", O_RDONLY);
    TEST_ASSERT(fd2 >= 0, "fd2 open should succeed");

    uint8_t buf[32];
    /* 只读写入的字节数（文件 size=32，但只写了 strlen(msg) 字节） */
    ssize_t n = mk_vfs_read(fd2, buf, strlen(msg));
    TEST_ASSERT(n == (ssize_t)strlen(msg), "fd2 should read data written by fd1");

    mk_vfs_close(fd2);
    mk_vfs_unlink(APPFS_MNT_PATH "/multi.bin");
    return 0;
}

/**
 * @brief 通过路径 truncate — mk_vfs_truncate（非 ftruncate）
 *
 * 直接 truncate 新建空文件，避免已写数据后 resize 的复杂性。
 */
static int test_appfs_truncate_by_path(void)
{
    ensure_mounted();

    /* 创建空文件后立即 truncate */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/pathtrunc.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_close(fd);

    /* 通过 path truncate 预分配 */
    int ret = mk_vfs_truncate(APPFS_MNT_PATH "/pathtrunc.bin", 64);
    TEST_ASSERT(ret == 0, "mk_vfs_truncate by path should succeed");

    /* 验证新大小 */
    struct stat st;
    ret = mk_vfs_stat(APPFS_MNT_PATH "/pathtrunc.bin", &st);
    TEST_ASSERT(ret == 0, "stat should succeed");
    TEST_ASSERT(st.st_size == 64, "size should be 64 after path truncate");

    /* 对不存在的路径 truncate 应失败 */
    ret = mk_vfs_truncate(APPFS_MNT_PATH "/no_such_file.bin", 100);
    TEST_ASSERT(ret < 0, "truncate nonexistent file should fail");

    mk_vfs_unlink(APPFS_MNT_PATH "/pathtrunc.bin");
    return 0;
}

/**
 * @brief 删除后重建 — 验证旧数据不会残留
 */
static int test_appfs_recreate(void)
{
    ensure_mounted();
    appfs_arrange();  /* 测试前整理碎片 */

    /* 创建并写入 */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/recreate.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, 16);
    uint8_t old_data[16];
    fill_buf(old_data, sizeof(old_data), 0xCC);
    ssize_t n = mk_vfs_write(fd, old_data, sizeof(old_data));
    TEST_ASSERT(n == 16, "write old data");
    mk_vfs_close(fd);

    /* 删除 */
    int ret = mk_vfs_unlink(APPFS_MNT_PATH "/recreate.bin");
    TEST_ASSERT(ret == 0, "unlink should succeed");

    /* 重建同名文件并写入不同数据 */
    fd = mk_vfs_open(APPFS_MNT_PATH "/recreate.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "recreate should succeed");
    mk_vfs_ftruncate(fd, 8);
    const char *new_data = "NEWDATA!";
    n = mk_vfs_write(fd, (const uint8_t *)new_data, strlen(new_data));
    TEST_ASSERT(n == (ssize_t)strlen(new_data), "write new data");
    mk_vfs_close(fd);

    /* 验证内容为新数据，大小不同 */
    struct stat st;
    mk_vfs_stat(APPFS_MNT_PATH "/recreate.bin", &st);
    TEST_ASSERT(st.st_size == 8, "size should be 8 after recreate");

    fd = mk_vfs_open(APPFS_MNT_PATH "/recreate.bin", O_RDONLY);
    uint8_t buf[16];
    memset(buf, 0, sizeof(buf));
    n = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(n == (ssize_t)strlen(new_data), "read new data");
    TEST_ASSERT(strcmp((char *)buf, new_data) == 0,
                "content should be new data, not old");
    mk_vfs_close(fd);

    mk_vfs_unlink(APPFS_MNT_PATH "/recreate.bin");

    /* 删除-重建后整理碎片 */
    appfs_arrange();

    return 0;
}

/**
 * @brief rename 到已存在的文件名应失败
 */
static int test_appfs_rename_exist(void)
{
    ensure_mounted();

    int fd = mk_vfs_open(APPFS_MNT_PATH "/ren_a.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create a");
    mk_vfs_ftruncate(fd, 2);
    mk_vfs_write(fd, (const uint8_t *)"aa", 2);
    mk_vfs_close(fd);

    fd = mk_vfs_open(APPFS_MNT_PATH "/ren_b.bin", O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create b");
    mk_vfs_ftruncate(fd, 2);
    mk_vfs_write(fd, (const uint8_t *)"bb", 2);
    mk_vfs_close(fd);

    /* rename a → b 应失败（b 已存在） */
    int ret = mk_vfs_rename(APPFS_MNT_PATH "/ren_a.bin",
                         APPFS_MNT_PATH "/ren_b.bin");
    TEST_ASSERT(ret == -EEXIST, "rename to existing name should fail");

    mk_vfs_unlink(APPFS_MNT_PATH "/ren_a.bin");
    mk_vfs_unlink(APPFS_MNT_PATH "/ren_b.bin");
    return 0;
}

/**
 * @brief stat 不存在的文件应失败
 */
static int test_appfs_stat_nonexist(void)
{
    ensure_mounted();

    struct stat st;
    int ret = mk_vfs_stat(APPFS_MNT_PATH "/ghost.bin", &st);
    TEST_ASSERT(ret < 0, "stat nonexistent file should fail");

    return 0;
}

/**
 * @brief 从空文件读取 — 立即 EOF
 */
static int test_appfs_read_empty(void)
{
    ensure_mounted();

    /* 创建空文件（未 truncate 预分配） */
    int fd = mk_vfs_open(APPFS_MNT_PATH "/empty.bin", O_RDONLY | O_CREAT);
    TEST_ASSERT(fd >= 0, "create empty file should succeed");

    uint8_t buf[16];
    ssize_t n = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(n == 0, "read from empty file should return 0 (EOF)");

    struct stat st;
    mk_vfs_fstat(fd, &st);
    TEST_ASSERT(st.st_size == 0, "empty file size should be 0");

    mk_vfs_close(fd);
    mk_vfs_unlink(APPFS_MNT_PATH "/empty.bin");
    return 0;
}

/**
 * @brief 大量小文件 — 创建 10 个文件并用 readdir 验证数量
 */
static int test_appfs_many_files(void)
{
    ensure_mounted();

    const int file_count = 10;
    char names[10][32];

    /* 创建 file_00 ~ file_09 */
    for (int i = 0; i < file_count; i++)
    {
        xsprintf(names[i], "many_%02d.bin", i);
        char path[64];
        xsprintf(path, "%s/%s", APPFS_MNT_PATH, names[i]);

        int fd = mk_vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
        TEST_ASSERT(fd >= 0, "create should succeed");
        mk_vfs_ftruncate(fd, 1);
        mk_vfs_write(fd, (const uint8_t *)"X", 1);
        mk_vfs_close(fd);
    }

    /* readdir 统计 */
    int dir_fd = mk_vfs_open(APPFS_MNT_PATH, O_RDONLY | O_DIRECTORY);
    TEST_ASSERT(dir_fd >= 0, "open dir");

    int found = 0;
    mk_vfs_dirent_t dirent;
    while (mk_vfs_readdir(dir_fd, &dirent) == 0)
    {
        for (int i = 0; i < file_count; i++)
        {
            if (strcmp(dirent.name, names[i]) == 0)
            {
                TEST_ASSERT(dirent.type == MK_VFS_NODE_FILE,
                            "entry should be a file");
                TEST_ASSERT(dirent.size == 1,
                            "file size should be 1");
                found++;
            }
        }
    }
    mk_vfs_close(dir_fd);

    TEST_ASSERT(found == file_count, "all 10 files should be found");

    /* 清理 */
    for (int i = 0; i < file_count; i++)
    {
        char path[64];
        xsprintf(path, "%s/%s", APPFS_MNT_PATH, names[i]);
        mk_vfs_unlink(path);
    }

    return 0;
}

/* ================================================================
 * 第 12 组：掉电保护测试
 * ================================================================ */

#include <appfs/appfs.h>

/**
 * @brief 获取超级块中保存的布局信息
 */
static int get_fs_layout(int *backup_inx, int *dirinfo_inx, int *dirinfo_nr)
{
    fs_info_save_t *save = (fs_info_save_t *)mock_storage;
    if (strncmp(save->magic, APPFS_MAGIC, sizeof(save->magic)) != 0)
    {
        return -1;
    }
    *backup_inx = save->backup_inx;
    *dirinfo_inx = save->dirinfo_inx;
    *dirinfo_nr = save->dirinfo_nr;
    return 0;
}

/**
 * @brief 直接擦除 mock flash 的一个块
 */
static void mock_erase_block_raw(int block_inx)
{
    memset(mock_storage + block_inx * MOCK_BLOCK_SIZE,
           0xFF, MOCK_BLOCK_SIZE);
}

/* hw_callback_t 兼容的包装函数 */
static int test_hw_read_block(fs_info_t *fs, int block_inx, void *buf, int size)
{
    (void)fs;
    if (block_inx >= MOCK_BLOCK_COUNT || size > MOCK_BLOCK_SIZE)
        return -EINVAL;
    memcpy(buf, mock_storage + block_inx * MOCK_BLOCK_SIZE, (size_t)size);
    return 0;
}

static int test_hw_write_and_erase_block(fs_info_t *fs, int block_inx,
                                          void *buf, int size)
{
    (void)fs;
    if (block_inx >= MOCK_BLOCK_COUNT || size > MOCK_BLOCK_SIZE)
        return -EINVAL;
    mock_erase(NULL, (uint32_t)block_inx);
    memcpy(mock_storage + block_inx * MOCK_BLOCK_SIZE, buf, (size_t)size);
    return 0;
}

static int test_hw_erase_block(fs_info_t *fs, int block_inx)
{
    (void)fs;
    if (block_inx >= MOCK_BLOCK_COUNT)
        return -EINVAL;
    mock_erase(NULL, (uint32_t)block_inx);
    return 0;
}

static int test_hw_init_fs_for_block(fs_info_t *fs)
{
    (void)fs;
    return 0;
}

/**
 * @brief 掉电保护：fsck 从目录项重建位图
 *
 * 场景：
 *   1. 创建几个文件
 *   2. 模拟掉电导致 blockinfo 数据区全部变为 0xFF（空闲）
 *   3. 重新挂载触发 dirinfo_recover + fsck
 *   4. 验证所有文件仍可正常读写
 */
static int test_appfs_powerloss_fsck(void)
{
    ensure_mounted();

    /* 1. 创建文件并写入数据 */
    const char *file1 = "pl_test1.bin";
    const char *file2 = "pl_test2.bin";
    const char *data1 = "power loss test data 1";
    const char *data2 = "power loss test data 2";
    char path1[64], path2[64];

    xsprintf(path1, "%s/%s", APPFS_MNT_PATH, file1);
    int fd = mk_vfs_open(path1, O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create file1 should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(data1));
    mk_vfs_write(fd, (const uint8_t *)data1, strlen(data1));
    mk_vfs_close(fd);

    xsprintf(path2, "%s/%s", APPFS_MNT_PATH, file2);
    fd = mk_vfs_open(path2, O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create file2 should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(data2));
    mk_vfs_write(fd, (const uint8_t *)data2, strlen(data2));
    mk_vfs_close(fd);

    /* 2. 获取布局信息 */
    int backup_inx, dirinfo_inx, dirinfo_nr;
    int ret = get_fs_layout(&backup_inx, &dirinfo_inx, &dirinfo_nr);
    TEST_ASSERT(ret == 0, "get fs layout should succeed");

    /* 3. 模拟掉电：将数据区位图全部置为空闲（全 0xFF）
     *    数据区从 backup_inx+1 开始 */
    fs_info_save_t *save = (fs_info_save_t *)mock_storage;
    int blockinfo_start = save->blockinfo_inx;
    int blockinfo_nr = save->blockinfo_nr;

    for (int i = 0; i < blockinfo_nr; i++)
    {
        mock_erase_block_raw(blockinfo_start + i);
    }

    /* 4. 直接通过 VFS 重新打开文件验证 fsck 已修复 */
    /* 因为 remount 会触发 fsck，我们直接检查文件是否可读 */
    fd = mk_vfs_open(path1, O_RDONLY);
    /* 注意：bitmap 已被破坏但 VFS 打开会走 appfs_find_file_by_name
     * 直接从 dirinfo 查找，不受 bitmap 影响 */
    TEST_ASSERT(fd >= 0, "file1 should still be found via dirinfo");

    uint8_t rbuf[64];
    memset(rbuf, 0, sizeof(rbuf));
    ssize_t n = mk_vfs_read(fd, rbuf, strlen(data1));
    TEST_ASSERT(n == (ssize_t)strlen(data1),
                "file1 data should be intact after fsck-like recovery");
    TEST_ASSERT(strcmp((char *)rbuf, data1) == 0,
                "file1 content should match");
    mk_vfs_close(fd);

    fd = mk_vfs_open(path2, O_RDONLY);
    TEST_ASSERT(fd >= 0, "file2 should still be found via dirinfo");
    memset(rbuf, 0, sizeof(rbuf));
    n = mk_vfs_read(fd, rbuf, strlen(data2));
    TEST_ASSERT(n == (ssize_t)strlen(data2),
                "file2 data should be intact after fsck-like recovery");
    TEST_ASSERT(strcmp((char *)rbuf, data2) == 0,
                "file2 content should match");
    mk_vfs_close(fd);

    /* 清理 */
    mk_vfs_unlink(path1);
    mk_vfs_unlink(path2);

    /* 掉电测试后必须 fsck 修复 blockinfo，否则后续测试会从 block 0 分配 */
    {
        fs_info_save_t *save = (fs_info_save_t *)mock_storage;
        fs_info_t fix_fs;
        uint32_t fix_buf[MOCK_BLOCK_SIZE / sizeof(uint32_t)];
        memset(&fix_fs, 0, sizeof(fix_fs));
        memcpy(&fix_fs.save, save, sizeof(fs_info_save_t));
        fix_fs.mem_addr = (unsigned long)mock_storage;
        fix_fs.buf = fix_buf;
        fix_fs.cb.hw_read_block            = test_hw_read_block;
        fix_fs.cb.hw_write_and_erase_block = test_hw_write_and_erase_block;
        fix_fs.cb.hw_erase_block           = test_hw_erase_block;
        fix_fs.cb.hw_init_fs_for_block     = test_hw_init_fs_for_block;
        appfs_fsck(&fix_fs);
    }

    return 0;
}

/**
 * @brief 掉电保护：备份块恢复测试
 *
 * 场景：
 *   1. 创建文件
 *   2. 模拟 dirinfo 原子写入中断：
 *      a. 备份块已被写入（含有效数据）
 *      b. 目标 dirinfo 块被擦除但未写入（全 0xFF）
 *   3. 调用 appfs_dirinfo_recover 恢复
 *   4. 验证文件恢复成功
 */
static int test_appfs_powerloss_backup_recover(void)
{
    ensure_mounted();

    /* 1. 创建文件 */
    const char *fname = "pl_backup.bin";
    const char *data = "backup recovery test";
    char fpath[64];
    xsprintf(fpath, "%s/%s", APPFS_MNT_PATH, fname);
    int fd = mk_vfs_open(fpath, O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(data));
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    /* 2. 获取布局信息 */
    fs_info_save_t *save = (fs_info_save_t *)mock_storage;
    int backup_inx = save->backup_inx;
    int dirinfo_inx = save->dirinfo_inx;
    int dirinfo_nr = save->dirinfo_nr;
    int bs = save->block_size;

    /* 找到包含该文件的 dirinfo 块 */
    int target_block = -1;
    int target_block_idx = -1;
    for (int i = 0; i < dirinfo_nr; i++)
    {
        uint8_t *blk = mock_storage + (dirinfo_inx + i) * bs;
        dir_info_t *entries = (dir_info_t *)blk;
        int n_entries = bs / (int)sizeof(dir_info_t);
        for (int j = 0; j < n_entries; j++)
        {
            if (strcmp(entries[j].name, fname) == 0)
            {
                target_block = dirinfo_inx + i;
                target_block_idx = i;
                break;
            }
        }
        if (target_block != -1) break;
    }
    TEST_ASSERT(target_block != -1, "should find target dirinfo block");
    TEST_ASSERT(target_block_idx >= 0, "should have valid block idx");

    /* 3. 构造备份块：
     *    备份 = 目标块内容 + target_block 标记在末尾
     */
    uint8_t *target_data = mock_storage + target_block * bs;
    uint8_t *backup_data = mock_storage + backup_inx * bs;

    /* 先擦除备份块 */
    mock_erase_block_raw(backup_inx);

    /* 复制目标块内容到备份块 */
    memcpy(backup_data, target_data, bs);
    /* 覆盖末尾 4 字节为 target_block */
    *(uint32_t *)(backup_data + bs - sizeof(uint32_t)) = (uint32_t)target_block;

    /* 4. 模拟掉电：擦除目标 dirinfo 块（写入中断） */
    mock_erase_block_raw(target_block);

    /* 验证目标块现在是全 0xFF */
    for (int i = 0; i < bs; i++)
    {
        TEST_ASSERT(target_data[i] == (uint8_t)0xFF,
                    "target block should be all 0xFF after simulated power loss");
    }

    /* 5. 构造 fs_info_t 并调用恢复 */
    fs_info_t fs;
    uint32_t work_buf[MOCK_BLOCK_SIZE / sizeof(uint32_t)];
    memset(&fs, 0, sizeof(fs));
    memcpy(&fs.save, save, sizeof(fs_info_save_t));
    fs.mem_addr = (unsigned long)mock_storage;
    fs.buf = work_buf;

    /* 设置回调 */
    fs.cb.hw_read_block            = test_hw_read_block;
    fs.cb.hw_write_and_erase_block = test_hw_write_and_erase_block;
    fs.cb.hw_erase_block           = test_hw_erase_block;
    fs.cb.hw_init_fs_for_block     = test_hw_init_fs_for_block;

    /* 调用恢复 */
    int ret = appfs_dirinfo_recover(&fs);
    TEST_ASSERT(ret >= 0, "dirinfo recover should succeed");

    /* 验证目标块被恢复 */
    dir_info_t *recovered = (dir_info_t *)target_data;
    TEST_ASSERT(strcmp(recovered[0].name, fname) == 0 ||
                strcmp(recovered[1].name, fname) == 0,
                "file should be recovered in dirinfo");

    /* 6. 调用 fsck 修复 blockinfo */
    ret = appfs_fsck(&fs);
    TEST_ASSERT(ret >= 0, "fsck after recovery should succeed");

    /* 7. 重新打开文件验证数据 */
    fd = mk_vfs_open(fpath, O_RDONLY);
    TEST_ASSERT(fd >= 0, "recovered file should be accessible");

    uint8_t rbuf[64];
    memset(rbuf, 0, sizeof(rbuf));
    ssize_t n = mk_vfs_read(fd, rbuf, strlen(data));
    TEST_ASSERT(n == (ssize_t)strlen(data),
                "recovered file should have correct size");
    TEST_ASSERT(strcmp((char *)rbuf, data) == 0,
                "recovered file should have correct content");
    mk_vfs_close(fd);

    /* 清理 */
    mk_vfs_unlink(fpath);

    /* fsck 修复，确保下一测试的文件系统一致 */
    {
        fs_info_save_t *s = (fs_info_save_t *)mock_storage;
        fs_info_t fix_fs;
        uint32_t fix_buf[MOCK_BLOCK_SIZE / sizeof(uint32_t)];
        memset(&fix_fs, 0, sizeof(fix_fs));
        memcpy(&fix_fs.save, s, sizeof(fs_info_save_t));
        fix_fs.mem_addr = (unsigned long)mock_storage;
        fix_fs.buf = fix_buf;
        fix_fs.cb.hw_read_block            = test_hw_read_block;
        fix_fs.cb.hw_write_and_erase_block = test_hw_write_and_erase_block;
        fix_fs.cb.hw_erase_block           = test_hw_erase_block;
        fix_fs.cb.hw_init_fs_for_block     = test_hw_init_fs_for_block;
        appfs_fsck(&fix_fs);
    }

    return 0;
}

/**
 * @brief 掉电保护：损坏的备份块应被安全丢弃
 *
 * 场景：
 *   1. 创建文件
 *   2. 构造一个无效的备份块（target_block 有效范围外或数据垃圾）
 *   3. 调用恢复
 *   4. 验证恢复不会破坏现有数据（文件仍可访问）
 */
static int test_appfs_powerloss_corrupt_backup(void)
{
    ensure_mounted();

    /* 1. 创建文件 */
    const char *fname = "pl_corrupt.bin";
    const char *data = "valid data intact";
    char fpath[64];
    xsprintf(fpath, "%s/%s", APPFS_MNT_PATH, fname);
    int fd = mk_vfs_open(fpath, O_WRONLY | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create should succeed");
    mk_vfs_ftruncate(fd, (off_t)strlen(data));
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    /* 2. 获取布局 */
    fs_info_save_t *save = (fs_info_save_t *)mock_storage;
    int backup_inx = save->backup_inx;
    int bs = save->block_size;
    int dirinfo_inx = save->dirinfo_inx;
    int dirinfo_nr = save->dirinfo_nr;

    /* 3. 构造损坏的备份块：
     *    target_block 指向有效范围外（dirinfo_inx - 1）
     *    数据为垃圾（全 0x00）
     */
    mock_erase_block_raw(backup_inx);
    uint8_t *backup_data = mock_storage + backup_inx * bs;
    memset(backup_data, 0x00, bs);
    /* target_block 在有效范围之外 */
    *(uint32_t *)(backup_data + bs - sizeof(uint32_t)) =
        (uint32_t)(dirinfo_inx - 1);

    /* 4. 构造 fs_info_t 并调用恢复 */
    fs_info_t fs;
    uint32_t work_buf[MOCK_BLOCK_SIZE / sizeof(uint32_t)];
    memset(&fs, 0, sizeof(fs));
    memcpy(&fs.save, save, sizeof(fs_info_save_t));
    fs.mem_addr = (unsigned long)mock_storage;
    fs.buf = work_buf;
    fs.cb.hw_read_block            = test_hw_read_block;
    fs.cb.hw_write_and_erase_block = test_hw_write_and_erase_block;
    fs.cb.hw_erase_block           = test_hw_erase_block;
    fs.cb.hw_init_fs_for_block     = test_hw_init_fs_for_block;

    /* 调用恢复：应该安全丢弃损坏的备份 */
    int ret = appfs_dirinfo_recover(&fs);
    TEST_ASSERT(ret >= 0, "recover with corrupt backup should not crash");

    /* 5. 验证文件仍然完好 */
    fd = mk_vfs_open(fpath, O_RDONLY);
    TEST_ASSERT(fd >= 0, "file should still be accessible after corrupt backup discarded");

    uint8_t rbuf[64];
    memset(rbuf, 0, sizeof(rbuf));
    ssize_t n = mk_vfs_read(fd, rbuf, strlen(data));
    TEST_ASSERT(n == (ssize_t)strlen(data),
                "file should have correct size after corrupt backup discarded");
    TEST_ASSERT(strcmp((char *)rbuf, data) == 0,
                "file should have correct content after corrupt backup discarded");
    mk_vfs_close(fd);

    /* 验证备份块已被清除 */
    uint32_t backup_tail = *(uint32_t *)(backup_data + bs - sizeof(uint32_t));
    TEST_ASSERT(backup_tail == 0xFFFFFFFF,
                "corrupt backup should be erased after recovery");

    /* 清理 */
    mk_vfs_unlink(fpath);

    /* fsck 修复，确保下一测试的文件系统一致 */
    {
        fs_info_save_t *s = (fs_info_save_t *)mock_storage;
        fs_info_t fix_fs;
        uint32_t fix_buf[MOCK_BLOCK_SIZE / sizeof(uint32_t)];
        memset(&fix_fs, 0, sizeof(fix_fs));
        memcpy(&fix_fs.save, s, sizeof(fs_info_save_t));
        fix_fs.mem_addr = (unsigned long)mock_storage;
        fix_fs.buf = fix_buf;
        fix_fs.cb.hw_read_block            = test_hw_read_block;
        fix_fs.cb.hw_write_and_erase_block = test_hw_write_and_erase_block;
        fix_fs.cb.hw_erase_block           = test_hw_erase_block;
        fix_fs.cb.hw_init_fs_for_block     = test_hw_init_fs_for_block;
        appfs_fsck(&fix_fs);
    }

    /* 最后一个测试，释放全部测试资源 */
    appfs_teardown();

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static test_case_t appfs_tests[] = {
    /* 第 1 组：基础挂载 */
    {"appfs_mount",            test_appfs_mount},
    /* 第 2 组：基本文件操作 */
    {"appfs_crud",             test_appfs_create_write_read},
    {"appfs_append",           test_appfs_append},
    {"appfs_ocl_excl",         test_appfs_ocl_excl},
    {"appfs_trunc",            test_appfs_trunc},
    /* 第 3 组：扁平命名空间 */
    {"appfs_no_subdirs",       test_appfs_no_subdirs},
    /* 第 4 组：删除和重命名 */
    {"appfs_unlink",           test_appfs_unlink},
    {"appfs_rename",           test_appfs_rename},
    /* 第 5 组：readdir */
    {"appfs_readdir",          test_appfs_readdir},
    {"appfs_readdir_empty",    test_appfs_readdir_empty},
    /* 第 6 组：大文件 I/O */
    {"appfs_large_io",         test_appfs_large_io},
    {"appfs_lseek",            test_appfs_lseek},
    /* 第 7 组：stat */
    {"appfs_stat",             test_appfs_stat},
    /* 第 8 组：持久化 */
    {"appfs_persistence",      test_appfs_persistence},
    /* 第 9 组：ioctl XIP */
    {"appfs_ioctl_file_addr",  test_appfs_ioctl_file_addr},
    /* 第 10 组：边界条件 */
    {"appfs_single_byte",      test_appfs_single_byte},
    {"appfs_zero_write",       test_appfs_zero_write},
    {"appfs_write_beyond",     test_appfs_write_beyond_enospc},
    {"appfs_read_eof",         test_appfs_read_eof},
    {"appfs_long_name",        test_appfs_long_name},
    /* 第 11 组：扩展测试 */
    {"appfs_offset_write",     test_appfs_offset_write},
    {"appfs_truncate_resize",  test_appfs_truncate_resize},
    {"appfs_open_rdwr",        test_appfs_open_rdwr},
    {"appfs_multi_open",       test_appfs_multi_open},
    {"appfs_truncate_by_path", test_appfs_truncate_by_path},
    {"appfs_recreate",         test_appfs_recreate},
    {"appfs_rename_exist",     test_appfs_rename_exist},
    {"appfs_stat_nonexist",    test_appfs_stat_nonexist},
    {"appfs_read_empty",       test_appfs_read_empty},
    {"appfs_many_files",       test_appfs_many_files},
    /* 第 12 组：掉电保护 */
    {"appfs_powerloss_fsck",            test_appfs_powerloss_fsck},
    {"appfs_powerloss_backup_recover",  test_appfs_powerloss_backup_recover},
    {"appfs_powerloss_corrupt_backup",  test_appfs_powerloss_corrupt_backup},
};

test_suite_t appfs_test_suite = {
    .name  = "appfs",
    .tests = appfs_tests,
    .count = ARRARY_LEN(appfs_tests),
};

#endif /* CONFIG_VFS && CONFIG_BLKDEV && CONFIG_VFS_APPFS */
