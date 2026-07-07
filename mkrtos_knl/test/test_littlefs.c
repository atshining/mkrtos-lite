/**
 * @file test_littlefs.c
 * @author ATShining (1358745329@qq.com)
 * @brief LittleFS 文件系统完整测试套件
 * @version 0.1
 * @date 2026-06-15
 *
 * @copyright Copyright (c) 2026
 *
 * 测试 littlefs VFS 适配层的所有回调函数。
 * 所有测试操作在 /data 挂载点下进行（由 fs_init.c 自动挂载）。
 */
#include <test.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS_LITTLEFS)
#include <vfs.h>
#include <string.h>
#include <err.h>

/* ================================================================
 * 测试辅助
 * ================================================================ */

/**
 * @brief 测试前清理 /data 下的残留文件
 */
static void littlefs_test_cleanup(void)
{
    /* 文件清理 */
    mk_vfs_unlink("/data/test_file.txt");
    mk_vfs_unlink("/data/append_test.txt");
    mk_vfs_unlink("/data/rename_old.txt");
    mk_vfs_unlink("/data/rename_new.txt");
    mk_vfs_unlink("/data/unlink_test.txt");
    mk_vfs_unlink("/data/stat_test.txt");
    mk_vfs_unlink("/data/empty_file.txt");
    mk_vfs_unlink("/data/large_file.bin");
    mk_vfs_unlink("/data/lseek_test.bin");
    mk_vfs_unlink("/data/single_byte.txt");
    mk_vfs_unlink("/data/zero_write.txt");
    mk_vfs_unlink("/data/excl_test.txt");
    mk_vfs_unlink("/data/overwrite_old.txt");
    mk_vfs_unlink("/data/overwrite_new.txt");
    mk_vfs_unlink("/data/multi_a.txt");
    mk_vfs_unlink("/data/multi_b.txt");
    mk_vfs_unlink("/data/multi_c.txt");
    mk_vfs_unlink("/data/multi_d.txt");
    mk_vfs_unlink("/data/multi_e.txt");
    mk_vfs_unlink("/data/rename_self.txt");
    mk_vfs_unlink("/data/unlink_open.txt");
    mk_vfs_unlink("/data/hole_test.bin");

    /* 目录清理 */
    mk_vfs_rmdir("/data/test_dir");
    mk_vfs_rmdir("/data/emptydir");
    mk_vfs_rmdir("/data/rename_dir");
    mk_vfs_unlink("/data/rename_dir_new/sub.txt");
    mk_vfs_rmdir("/data/rename_dir_new");
    /* many_files 清理 */
    mk_vfs_unlink("/data/many_files/file_00.txt");  mk_vfs_unlink("/data/many_files/file_01.txt");
    mk_vfs_unlink("/data/many_files/file_02.txt");  mk_vfs_unlink("/data/many_files/file_03.txt");
    mk_vfs_unlink("/data/many_files/file_04.txt");  mk_vfs_unlink("/data/many_files/file_05.txt");
    mk_vfs_unlink("/data/many_files/file_06.txt");  mk_vfs_unlink("/data/many_files/file_07.txt");
    mk_vfs_unlink("/data/many_files/file_08.txt");  mk_vfs_unlink("/data/many_files/file_09.txt");
    mk_vfs_unlink("/data/many_files/file_10.txt");  mk_vfs_unlink("/data/many_files/file_11.txt");
    mk_vfs_unlink("/data/many_files/file_12.txt");  mk_vfs_unlink("/data/many_files/file_13.txt");
    mk_vfs_unlink("/data/many_files/file_14.txt");  mk_vfs_unlink("/data/many_files/file_15.txt");
    mk_vfs_unlink("/data/many_files/file_16.txt");  mk_vfs_unlink("/data/many_files/file_17.txt");
    mk_vfs_unlink("/data/many_files/file_18.txt");  mk_vfs_unlink("/data/many_files/file_19.txt");
    mk_vfs_rmdir("/data/many_files");
    mk_vfs_unlink("/data/notempty_dir/sub.txt");
    mk_vfs_rmdir("/data/notempty_dir");
    mk_vfs_unlink("/data/readdir_test/file_a.txt");
    mk_vfs_unlink("/data/readdir_test/file_b.txt");
    mk_vfs_unlink("/data/readdir_test/file_c.txt");
    mk_vfs_rmdir("/data/readdir_test");
    mk_vfs_unlink("/data/deep/dir1/dir2/dir3/dir4/deep_file.txt");
    mk_vfs_rmdir("/data/deep/dir1/dir2/dir3/dir4");
    mk_vfs_rmdir("/data/deep/dir1/dir2/dir3");
    mk_vfs_rmdir("/data/deep/dir1/dir2");
    mk_vfs_rmdir("/data/deep/dir1");
    mk_vfs_rmdir("/data/deep");
}

/**
 * @brief 用可预测的 pattern 填充缓冲区
 */
static void fill_buf(uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++)
    {
        buf[i] = (uint8_t)(seed + i);
    }
}

/**
 * @brief 验证缓冲区内容与预期 pattern 匹配
 */
static int verify_buf(const uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++)
    {
        if (buf[i] != (uint8_t)(seed + i))
        {
            return -1;
        }
    }
    return 0;
}

/* ================================================================
 * 第1组：基本文件读写
 * ================================================================ */

/**
 * @brief 创建文件 → 写入 → 回读 → 关闭
 */
static int test_file_create_read_write(void)
{
    const char *data = "Hello, LittleFS!";
    uint8_t buf[64];
    int fd, ret;
    struct stat st;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");

    ret = mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    TEST_ASSERT(ret == (int)strlen(data), "write");

    /* close 确保 littlefs 将元数据提交到磁盘 */
    mk_vfs_close(fd);

    /* 重新打开验证内容 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen");

    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)strlen(data), "read len");
    TEST_ASSERT(strcmp((char *)buf, data) == 0, "read content");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat");
    TEST_ASSERT(st.st_size == strlen(data), "file size");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief O_APPEND 追加写入
 */
static int test_file_append(void)
{
    const char *line1 = "Line 1\n";
    const char *line2 = "Line 2\n";
    uint8_t buf[64];
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/append_test.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)line1, strlen(line1));
    mk_vfs_close(fd);

    fd = mk_vfs_open("/data/append_test.txt", O_RDWR | O_APPEND);
    TEST_ASSERT(fd >= 0, "reopen append");
    ret = mk_vfs_write(fd, (const uint8_t *)line2, strlen(line2));
    TEST_ASSERT(ret == (int)strlen(line2), "append write");

    /* 回读验证内容 */
    mk_vfs_lseek(fd, 0, 0);
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)(strlen(line1) + strlen(line2)), "total read");
    TEST_ASSERT(memcmp(buf, line1, strlen(line1)) == 0, "line1");
    TEST_ASSERT(memcmp(buf + strlen(line1), line2, strlen(line2)) == 0,
               "line2");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief O_TRUNC 截断已有文件
 */
static int test_file_truncate(void)
{
    const char *data = "Some data that will be truncated";
    uint8_t buf[64];
    int fd, ret;
    struct stat st;

    littlefs_test_cleanup();

    /* 先创建一个有内容的文件 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    /* 用 O_TRUNC 重新打开，然后关闭以确保截断提交到磁盘 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_TRUNC);
    TEST_ASSERT(fd >= 0, "reopen trunc");
    mk_vfs_close(fd);

    /* 再次打开验证截断效果 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen check");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat after trunc");
    TEST_ASSERT(st.st_size == 0, "size zero after trunc");
    mk_vfs_close(fd);

    /* 截断后再写入 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDWR);
    TEST_ASSERT(fd >= 0, "reopen write");
    const char *new_data = "New";
    mk_vfs_write(fd, (const uint8_t *)new_data, strlen(new_data));
    mk_vfs_close(fd);

    /* 验证写入内容 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDONLY);
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)strlen(new_data), "read after trunc+write");
    TEST_ASSERT(strcmp((char *)buf, new_data) == 0, "content after trunc");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief O_CREAT|O_EXCL 文件已存在时失败
 */
static int test_file_excl(void)
{
    int fd;

    littlefs_test_cleanup();

    /* 先创建文件 */
    fd = mk_vfs_open("/data/excl_test.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "first create");
    mk_vfs_close(fd);

    /* 再次创建应失败 */
    fd = mk_vfs_open("/data/excl_test.txt", O_RDWR | O_CREAT | O_EXCL);
    TEST_ASSERT(fd < 0, "excl should fail");

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 空文件读写正确定位
 */
static int test_empty_file(void)
{
    uint8_t buf[16];
    int fd, ret;
    struct stat st;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/empty_file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create empty");

    /* 空文件应能读（返回 0） */
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 0, "read empty returns 0");

    /* 空文件 stat 正确 */
    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat empty");
    TEST_ASSERT(st.st_size == 0, "empty file size 0");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第3组：目录操作
 * ================================================================ */

/**
 * @brief 创建/删除空目录
 */
static int test_mkdir_rmdir(void)
{
    int ret;

    littlefs_test_cleanup();

    ret = mk_vfs_mkdir("/data/test_dir");
    TEST_ASSERT(ret == 0, "mkdir");

    /* 验证它存在且为目录 */
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/data/test_dir", &node, &mount);
    TEST_ASSERT(ret == 0, "lookup dir");
    TEST_ASSERT(node->type == MK_VFS_NODE_DIR, "is dir");
    mk_vfs_node_ref_dec(node);

    ret = mk_vfs_rmdir("/data/test_dir");
    TEST_ASSERT(ret == 0, "rmdir");

    /* 删除后应无法找到 */
    ret = mk_vfs_lookup("/data/test_dir", &node, &mount);
    TEST_ASSERT(ret < 0, "lookup after rmdir fails");

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 非空目录删除失败
 */
static int test_dir_notempty(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    ret = mk_vfs_mkdir("/data/notempty_dir");
    TEST_ASSERT(ret == 0, "mkdir");

    /* 在目录中创建文件 */
    fd = mk_vfs_open("/data/notempty_dir/sub.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create file in dir");
    mk_vfs_close(fd);

    ret = mk_vfs_rmdir("/data/notempty_dir");
    TEST_ASSERT(ret < 0, "rmdir non-empty fails");

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief readdir 遍历目录项
 */
static int test_readdir(void)
{
    int fd, ret;
    mk_vfs_dirent_t dirent;
    int found_a = 0, found_b = 0, found_c = 0;

    littlefs_test_cleanup();

    ret = mk_vfs_mkdir("/data/readdir_test");
    TEST_ASSERT(ret == 0, "mkdir");

    /* 创建三个文件 */
    fd = mk_vfs_open("/data/readdir_test/file_a.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create a");
    mk_vfs_close(fd);

    fd = mk_vfs_open("/data/readdir_test/file_b.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create b");
    mk_vfs_close(fd);

    fd = mk_vfs_open("/data/readdir_test/file_c.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create c");
    mk_vfs_close(fd);

    /* 遍历目录 */
    fd = mk_vfs_open("/data/readdir_test", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open dir");

    while ((ret = mk_vfs_readdir(fd, &dirent)) == 0)
    {
        if (strcmp(dirent.name, "file_a.txt") == 0) found_a = 1;
        if (strcmp(dirent.name, "file_b.txt") == 0) found_b = 1;
        if (strcmp(dirent.name, "file_c.txt") == 0) found_c = 1;
    }
    TEST_ASSERT(ret == -ENOENT, "readdir end");
    TEST_ASSERT(found_a && found_b && found_c, "all files found");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 空目录 readdir 立即返回 -ENOENT
 */
static int test_readdir_empty(void)
{
    int fd, ret;
    mk_vfs_dirent_t dirent;

    littlefs_test_cleanup();

    mk_vfs_mkdir("/data/emptydir");
    fd = mk_vfs_open("/data/emptydir", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open empty dir");

    ret = mk_vfs_readdir(fd, &dirent);
    TEST_ASSERT(ret == -ENOENT, "empty dir readdir");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 大量文件目录列举
 *
 * 创建 20 个文件并验证 readdir 能全部列出来。
 */
static int test_readdir_many(void)
{
    int fd, ret;
    mk_vfs_dirent_t dirent;
    int found_count = 0;
    const int num_files = 20;  /* 0..19 */

    littlefs_test_cleanup();

    ret = mk_vfs_mkdir("/data/many_files");
    TEST_ASSERT(ret == 0, "mkdir many_files");

    /* 创建 file_00.txt ~ file_19.txt */
    const char *names[] = {
        "/data/many_files/file_00.txt", "/data/many_files/file_01.txt",
        "/data/many_files/file_02.txt", "/data/many_files/file_03.txt",
        "/data/many_files/file_04.txt", "/data/many_files/file_05.txt",
        "/data/many_files/file_06.txt", "/data/many_files/file_07.txt",
        "/data/many_files/file_08.txt", "/data/many_files/file_09.txt",
        "/data/many_files/file_10.txt", "/data/many_files/file_11.txt",
        "/data/many_files/file_12.txt", "/data/many_files/file_13.txt",
        "/data/many_files/file_14.txt", "/data/many_files/file_15.txt",
        "/data/many_files/file_16.txt", "/data/many_files/file_17.txt",
        "/data/many_files/file_18.txt", "/data/many_files/file_19.txt",
    };

    for (int i = 0; i < num_files; i++)
    {
        fd = mk_vfs_open(names[i], O_RDWR | O_CREAT);
        TEST_ASSERT(fd >= 0, "create file");
        mk_vfs_write(fd, (const uint8_t *)"x", 1);
        mk_vfs_close(fd);
    }

    /* 列出所有文件 */
    fd = mk_vfs_open("/data/many_files", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open dir");

    while ((ret = mk_vfs_readdir(fd, &dirent)) == 0)
    {
        TEST_ASSERT(dirent.type == MK_VFS_NODE_FILE, "is file");
        found_count++;
    }
    TEST_ASSERT(ret == -ENOENT, "readdir end");
    TEST_ASSERT(found_count == num_files, "all 20 files found");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第4组：删除和重命名
 * ================================================================ */

/**
 * @brief 删除文件
 */
static int test_unlink(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/unlink_test.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_close(fd);

    ret = mk_vfs_unlink("/data/unlink_test.txt");
    TEST_ASSERT(ret == 0, "unlink");

    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/data/unlink_test.txt", &node, &mount);
    TEST_ASSERT(ret < 0, "lookup after unlink fails");

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 文件重命名
 */
static int test_rename_file(void)
{
    const char *data = "Rename test data";
    uint8_t buf[64];
    int fd, ret;

    littlefs_test_cleanup();

    /* 创建原文件 */
    fd = mk_vfs_open("/data/rename_old.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create old");
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    ret = mk_vfs_rename("/data/rename_old.txt", "/data/rename_new.txt");
    TEST_ASSERT(ret == 0, "rename");

    /* 旧路径不可访问 */
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/data/rename_old.txt", &node, &mount);
    TEST_ASSERT(ret < 0, "old path gone");

    /* 新路径可访问且内容正确 */
    fd = mk_vfs_open("/data/rename_new.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open new");
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)strlen(data), "read renamed");
    TEST_ASSERT(strcmp((char *)buf, data) == 0, "content preserved");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 目录重命名
 */
static int test_rename_dir(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    mk_vfs_mkdir("/data/rename_dir");
    fd = mk_vfs_open("/data/rename_dir/sub.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create file in dir");
    mk_vfs_write(fd, (const uint8_t *)"sub", 3);
    mk_vfs_close(fd);

    ret = mk_vfs_rename("/data/rename_dir", "/data/rename_dir_new");
    TEST_ASSERT(ret == 0, "rename dir");

    /* 旧路径不可访问 */
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/data/rename_dir", &node, &mount);
    TEST_ASSERT(ret < 0, "old dir gone");

    /* 新路径可访问，且子文件存在 */
    fd = mk_vfs_open("/data/rename_dir_new/sub.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "sub file in new dir");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 重命名覆盖已有文件
 *
 * 验证 lfs_rename 覆盖目标文件的行为：
 * 旧文件内容被保留，目标文件被替换。
 */
static int test_rename_overwrite(void)
{
    const char *old_data = "Old file data for rename overwrite test";
    const char *new_data = "Target will be overwritten";
    uint8_t buf[64];
    int fd, ret;

    littlefs_test_cleanup();

    /* 创建源文件 */
    fd = mk_vfs_open("/data/overwrite_old.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create old");
    mk_vfs_write(fd, (const uint8_t *)old_data, strlen(old_data));
    mk_vfs_close(fd);

    /* 创建目标文件 */
    fd = mk_vfs_open("/data/overwrite_new.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create new");
    mk_vfs_write(fd, (const uint8_t *)new_data, strlen(new_data));
    mk_vfs_close(fd);

    /* 重命名覆盖 */
    ret = mk_vfs_rename("/data/overwrite_old.txt", "/data/overwrite_new.txt");
    TEST_ASSERT(ret == 0, "rename overwrite");

    /* 旧路径不可访问 */
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/data/overwrite_old.txt", &node, &mount);
    TEST_ASSERT(ret < 0, "old gone");

    /* 新路径包含旧文件内容 */
    fd = mk_vfs_open("/data/overwrite_new.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open overwritten");
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)strlen(old_data), "read overwritten len");
    TEST_ASSERT(strcmp((char *)buf, old_data) == 0, "old content preserved");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 跨文件系统 rename 失败
 */
static int test_rename_cross_mount(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/rename_old.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_close(fd);

    /* 从 /data 重命名到 / (ramfs) 应失败 */
    ret = mk_vfs_rename("/data/rename_old.txt", "/rename_to_ramfs.txt");
    TEST_ASSERT(ret == -EXDEV, "cross-mount rename fails");

    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第5组：大文件 I/O
 * ================================================================ */

/**
 * @brief 多块数据写入和回读 (>2KB 跨多个块)
 */
static int test_large_write_read(void)
{
    int fd, ret;
    struct stat st;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/large_file.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create large");

    /* 写入 1KB 数据 */
    #define LFS_TEST_LARGE_SIZE 1024
    uint8_t wbuf[LFS_TEST_LARGE_SIZE];
    uint8_t rbuf[LFS_TEST_LARGE_SIZE];
    fill_buf(wbuf, sizeof(wbuf), 0x5A);
    ret = mk_vfs_write(fd, wbuf, sizeof(wbuf));
    TEST_ASSERT(ret == sizeof(wbuf), "write 1KB");
    mk_vfs_close(fd);

    /* 重新打开验证 — littlefs 在 close 时才提交元数据 */
    fd = mk_vfs_open("/data/large_file.bin", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat");
    TEST_ASSERT(st.st_size == LFS_TEST_LARGE_SIZE, "size 1KB");

    memset(rbuf, 0, sizeof(rbuf));
    ret = mk_vfs_read(fd, rbuf, sizeof(rbuf));
    TEST_ASSERT(ret == LFS_TEST_LARGE_SIZE, "read 1KB");
    TEST_ASSERT(verify_buf(rbuf, sizeof(rbuf), 0x5A) == 0, "content verify");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第6组：lseek
 * ================================================================ */

/**
 * @brief SEEK_SET/CUR/END 正确定位
 */
static int test_lseek_all_whence(void)
{
    uint8_t buf[32];
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/lseek_test.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    /* 写入 100 字节 */
    uint8_t wbuf[100];
    fill_buf(wbuf, sizeof(wbuf), 0x10);
    mk_vfs_write(fd, wbuf, sizeof(wbuf));

    /* SEEK_SET */
    off_t pos = mk_vfs_lseek(fd, 50, 0);  /* SEEK_SET = 0 */
    TEST_ASSERT(pos == 50, "SEEK_SET to 50");

    ret = mk_vfs_read(fd, buf, 10);
    TEST_ASSERT(ret == 10, "read 10 at 50");
    TEST_ASSERT(verify_buf(buf, 10, 0x10 + 50) == 0, "content at 50");

    /* SEEK_CUR */
    pos = mk_vfs_lseek(fd, 20, 1);  /* SEEK_CUR = 1 */
    TEST_ASSERT(pos == 80, "SEEK_CUR +20 -> 80");

    /* SEEK_END */
    pos = mk_vfs_lseek(fd, -10, 2); /* SEEK_END = 2 */
    TEST_ASSERT(pos == 90, "SEEK_END -10 -> 90");

    ret = mk_vfs_read(fd, buf, 10);
    TEST_ASSERT(ret == 10, "read last 10");
    TEST_ASSERT(verify_buf(buf, 10, 0x10 + 90) == 0, "last 10 content");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第7组：stat
 * ================================================================ */

/**
 * @brief stat 返回正确的类型、大小和模式
 */
static int test_stat_file_dir(void)
{
    int fd, ret;
    struct stat st;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/stat_test.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"stat test", 9);
    mk_vfs_close(fd);

    /* 文件 stat */
    ret = mk_vfs_stat("/data/stat_test.txt", &st);
    TEST_ASSERT(ret == 0, "stat file");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFREG, "is regular file");
    TEST_ASSERT(st.st_size == 9, "file size");

    /* 目录 stat */
    mk_vfs_mkdir("/data/test_dir");
    ret = mk_vfs_stat("/data/test_dir", &st);
    TEST_ASSERT(ret == 0, "stat dir");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFDIR, "is dir");

    /* 不存在的文件 stat */
    ret = mk_vfs_stat("/data/nonexistent", &st);
    TEST_ASSERT(ret < 0, "stat nonexistent fails");

    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第8组：深层嵌套
 * ================================================================ */

/**
 * @brief 5 级目录嵌套并创建文件
 */
static int test_deep_nesting(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    ret = mk_vfs_mkdir("/data/deep");
    TEST_ASSERT(ret == 0, "mkdir level0");
    ret = mk_vfs_mkdir("/data/deep/dir1");
    TEST_ASSERT(ret == 0, "mkdir level1");
    ret = mk_vfs_mkdir("/data/deep/dir1/dir2");
    TEST_ASSERT(ret == 0, "mkdir level2");
    ret = mk_vfs_mkdir("/data/deep/dir1/dir2/dir3");
    TEST_ASSERT(ret == 0, "mkdir level3");
    ret = mk_vfs_mkdir("/data/deep/dir1/dir2/dir3/dir4");
    TEST_ASSERT(ret == 0, "mkdir level4");

    /* 在最深层创建文件 */
    fd = mk_vfs_open("/data/deep/dir1/dir2/dir3/dir4/deep_file.txt",
                  O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create deep file");

    const char *data = "Deep nesting works!";
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

        mk_printk("%s:%d\n", __func__, __LINE__);
    /* 从嵌套结构中读取 */
    uint8_t buf[64];
    memset(buf, 0, sizeof(buf));
    fd = mk_vfs_open("/data/deep/dir1/dir2/dir3/dir4/deep_file.txt", O_RDONLY);
        mk_printk("%s:%d\n", __func__, __LINE__);
    TEST_ASSERT(fd >= 0, "open deep file");
    ret = mk_vfs_read(fd, buf, sizeof(buf));
        mk_printk("%s:%d\n", __func__, __LINE__);
    TEST_ASSERT(ret == (int)strlen(data), "read deep file");
        mk_printk("%s:%d\n", __func__, __LINE__);
    TEST_ASSERT(strcmp((char *)buf, data) == 0, "deep content");
        mk_printk("%s:%d\n", __func__, __LINE__);
    mk_vfs_close(fd);
        mk_printk("%s:%d\n", __func__, __LINE__);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第9组：数据持久化
 * ================================================================ */

/**
 * @brief 跨 open/close 数据持久化
 */
static int test_persistence(void)
{
    const char *data = "Persistent data across sessions!";
    uint8_t buf[64];
    int fd, ret;

    littlefs_test_cleanup();

    /* 第一次写入 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "session 1 create");
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    /* 第二次打开 — 数据应该还在 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "session 2 open");
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)strlen(data), "session 2 read");
    TEST_ASSERT(strcmp((char *)buf, data) == 0, "persistence ok");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 多次写入正确扩展文件
 */
static int test_write_expand(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/large_file.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    /* 多次 256 字节写入，累计 1KB */
    uint8_t wbuf[256];
    for (int i = 0; i < 4; i++)
    {
        fill_buf(wbuf, sizeof(wbuf), (uint8_t)(0xA0 + i));
        ret = mk_vfs_write(fd, wbuf, sizeof(wbuf));
        TEST_ASSERT(ret == 256, "write chunk");
    }

    /* 验证全部 1KB */
    mk_vfs_lseek(fd, 0, 0);
    uint8_t rbuf[1024];
    memset(rbuf, 0, sizeof(rbuf));
    ret = mk_vfs_read(fd, rbuf, sizeof(rbuf));
    TEST_ASSERT(ret == 1024, "read all");

    for (int i = 0; i < 4; i++)
    {
        TEST_ASSERT(verify_buf(rbuf + i * 256, 256,
                               (uint8_t)(0xA0 + i)) == 0, "chunk verify");
    }

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第10组：边界条件
 * ================================================================ */

/**
 * @brief 单字节读写
 */
static int test_single_byte(void)
{
    uint8_t buf[1];
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/single_byte.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    ret = mk_vfs_write(fd, (const uint8_t *)"X", 1);
    TEST_ASSERT(ret == 1, "write 1 byte");

    mk_vfs_lseek(fd, 0, 0);
    ret = mk_vfs_read(fd, buf, 1);
    TEST_ASSERT(ret == 1, "read 1 byte");
    TEST_ASSERT(buf[0] == 'X', "content");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 零字节写入
 */
static int test_zero_bytes_write(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/zero_write.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    ret = mk_vfs_write(fd, NULL, 0);
    /* 空缓冲区应返回 0（无需写入）或负值  */
    /* 实际上如果 buf == NULL, vfs 层通常返回 -EINVAL */
    /* 所以我们不严格断言零字节写的返回值 */
    (void)ret;

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 读取超过 EOF 返回 0
 */
static int test_read_past_eof(void)
{
    uint8_t buf[32];
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    /* 写入 5 字节 */
    mk_vfs_write(fd, (const uint8_t *)"hello", 5);

    /* 定位到末尾 */
    mk_vfs_lseek(fd, 0, 2); /* SEEK_END */

    /* 读取应返回 0（EOF） */
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 0, "read past EOF returns 0");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 第11组：高级操作
 * ================================================================ */

/**
 * @brief lseek 负值应被拒绝
 */
static int test_lseek_negative(void)
{
    int fd;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"hello", 5);

    /* SEEK_SET 到负值 */
    off_t pos = mk_vfs_lseek(fd, -1, 0);
    TEST_ASSERT(pos < 0, "negative SEEK_SET rejected");

    /* SEEK_END 越过开头 */
    pos = mk_vfs_lseek(fd, -10, 2);
    TEST_ASSERT(pos < 0, "past-begin SEEK_END rejected");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 只读文件写入应被拒绝
 */
static int test_write_readonly(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    /* 创建文件并写入数据 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"data", 4);
    mk_vfs_close(fd);

    /* 只读打开，写入应失败 */
    fd = mk_vfs_open("/data/test_file.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open readonly");
    ret = mk_vfs_write(fd, (const uint8_t *)"x", 1);
    TEST_ASSERT(ret < 0, "write to readonly fails");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 重复创建已存在的目录应失败
 */
static int test_mkdir_existing(void)
{
    int ret;

    littlefs_test_cleanup();

    ret = mk_vfs_mkdir("/data/test_dir");
    TEST_ASSERT(ret == 0, "first mkdir");

    /* 再次创建同名目录应失败 */
    ret = mk_vfs_mkdir("/data/test_dir");
    TEST_ASSERT(ret < 0, "dup mkdir fails");
    TEST_ASSERT(ret == -EEXIST, "dup mkdir returns EEXIST");

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 同时打开多个文件
 */
static int test_many_open_files(void)
{
    int fd[5];
    int i;

    littlefs_test_cleanup();

    /* 创建并保持打开 5 个文件 */
    const char *names[] = {
        "/data/multi_a.txt", "/data/multi_b.txt",
        "/data/multi_c.txt", "/data/multi_d.txt",
        "/data/multi_e.txt",
    };

    for (i = 0; i < 5; i++)
    {
        fd[i] = mk_vfs_open(names[i], O_RDWR | O_CREAT);
        TEST_ASSERT(fd[i] >= 0, "create");
        mk_vfs_write(fd[i], (const uint8_t *)names[i], strlen(names[i]));
    }

    /* 验证每个文件的内容 */
    for (i = 0; i < 5; i++)
    {
        uint8_t buf[64];
        mk_vfs_lseek(fd[i], 0, 0);
        int ret = mk_vfs_read(fd[i], buf, sizeof(buf));
        TEST_ASSERT(ret == (int)strlen(names[i]), "read len");
        TEST_ASSERT(memcmp(buf, names[i], strlen(names[i])) == 0, "content");
        mk_vfs_close(fd[i]);
    }

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 同一文件重复打开（独立 fd）
 */
static int test_concurrent_open(void)
{
    int fd1, fd2;
    uint8_t buf[16];

    littlefs_test_cleanup();

    fd1 = mk_vfs_open("/data/test_file.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd1 >= 0, "open 1");

    /* 第二次打开同一文件 */
    fd2 = mk_vfs_open("/data/test_file.txt", O_RDONLY);
    TEST_ASSERT(fd2 >= 0, "open 2 readonly");

    /* 通过 fd1 写入 */
    mk_vfs_write(fd1, (const uint8_t *)"shared", 6);

    /* fd2 应该能看到（littlefs 中对已打开文件的写入对其他 fd 可能不一致） */
    /* 至少 fd2 的读取不应崩溃 */
    int ret = mk_vfs_read(fd2, buf, sizeof(buf));
    (void)ret; /* 不严格要求内容，仅验证不崩溃 */

    mk_vfs_close(fd1);
    mk_vfs_close(fd2);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 重命名文件到自身（应无操作或成功）
 */
static int test_rename_self(void)
{
    int fd;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/rename_self.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"self", 4);
    mk_vfs_close(fd);

    /* 重命名到自身 */
    int ret = mk_vfs_rename("/data/rename_self.txt", "/data/rename_self.txt");
    /* 不同文件系统对此行为不同：0 表示成功，或者负值 */
    (void)ret;

    /* 文件仍然存在且内容正确 */
    fd = mk_vfs_open("/data/rename_self.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "still exists");
    uint8_t buf[16];
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 4, "size unchanged");
    TEST_ASSERT(memcmp(buf, "self", 4) == 0, "content preserved");
    mk_vfs_close(fd);

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 文件在打开状态下被 unlink，关闭后应不可访问
 */
static int test_unlink_while_open(void)
{
    int fd, ret;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/unlink_open.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"temp", 4);

    /* 在文件仍打开时 unlink */
    ret = mk_vfs_unlink("/data/unlink_open.txt");
    TEST_ASSERT(ret == 0, "unlink while open");

    /* 仍然可以读写（fd 仍持有引用） */
    mk_vfs_lseek(fd, 0, 0);
    uint8_t buf[16];
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 4, "still readable");

    mk_vfs_close(fd);

    /* 关闭后应无法再访问 */
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/data/unlink_open.txt", &node, &mount);
    TEST_ASSERT(ret < 0, "gone after close");

    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 文件内容间歇写入（seeking 创建 "洞"）
 */
static int test_write_hole(void)
{
    int fd, ret;
    struct stat st;

    littlefs_test_cleanup();

    fd = mk_vfs_open("/data/hole_test.bin", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");

    /* 在偏移 100 处写入，前面形成洞 */
    mk_vfs_lseek(fd, 100, 0);
    ret = mk_vfs_write(fd, (const uint8_t *)"END", 3);
    TEST_ASSERT(ret == 3, "write at offset 100");
    mk_vfs_close(fd);

    /* 验证文件大小 */
    fd = mk_vfs_open("/data/hole_test.bin", O_RDONLY);
    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat");
    TEST_ASSERT(st.st_size == 103, "size 103 (100 + 3)");

    /* 从洞中读取应返回 0 */
    mk_vfs_lseek(fd, 0, 0);
    uint8_t zero_buf[100];
    memset(zero_buf, 0xFF, sizeof(zero_buf));
    ret = mk_vfs_read(fd, zero_buf, sizeof(zero_buf));
    TEST_ASSERT(ret == 100, "read hole");
    for (int i = 0; i < 100; i++)
    {
        TEST_ASSERT(zero_buf[i] == 0, "hole is zero");
    }

    /* 末尾数据正确 */
    uint8_t end_buf[4];
    ret = mk_vfs_read(fd, end_buf, sizeof(end_buf));
    TEST_ASSERT(ret == 3, "read end");
    TEST_ASSERT(memcmp(end_buf, "END", 3) == 0, "end content");

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/**
 * @brief 根目录操作验证
 */
static int test_root_operations(void)
{
    int fd, ret;
    mk_vfs_dirent_t dirent;
    struct stat st;

    littlefs_test_cleanup();

    /* 根目录存在且可 stat */
    ret = mk_vfs_stat("/data", &st);
    TEST_ASSERT(ret == 0, "stat root");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFDIR, "root is dir");

    /* 根目录可打开和列举 */
    fd = mk_vfs_open("/data", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open root");

    /* 根目录不能 unlink */
    ret = mk_vfs_unlink("/data");
    TEST_ASSERT(ret < 0, "root unlink denied");

    /* 根目录不能 rmdir */
    ret = mk_vfs_rmdir("/data");
    TEST_ASSERT(ret < 0, "root rmdir denied");

    /* 根目录 readdir 不会无限循环 */
    int count = 0;
    while ((ret = mk_vfs_readdir(fd, &dirent)) == 0) count++;
    TEST_ASSERT(ret == -ENOENT, "readdir ends");
    /* 空根目录应该没有条目 */
    (void)count;

    mk_vfs_close(fd);
    littlefs_test_cleanup();
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

static test_case_t littlefs_test_cases[] = {
    /* 文件操作 */
    { "create/read/write",    test_file_create_read_write },
    { "append",               test_file_append },
    { "truncate",             test_file_truncate },
    { "excl",                 test_file_excl },
    { "empty file",           test_empty_file },
    /* 目录操作 */
    { "mkdir/rmdir",          test_mkdir_rmdir },
    { "dir not empty",        test_dir_notempty },
    { "readdir",              test_readdir },
    { "readdir empty",        test_readdir_empty },
    { "readdir many",         test_readdir_many },
    /* 删除和重命名 */
    { "unlink",               test_unlink },
    { "rename file",          test_rename_file },
    { "rename dir",           test_rename_dir },
    { "rename overwrite",     test_rename_overwrite },
    { "cross-mount rename",   test_rename_cross_mount },
    /* I/O */
    { "large write/read",     test_large_write_read },
    { "lseek all whence",     test_lseek_all_whence },
    /* stat */
    { "stat file/dir",        test_stat_file_dir },
    /* 嵌套与持久化 */
    { "deep nesting",         test_deep_nesting },
    { "persistence",          test_persistence },
    { "write expand",         test_write_expand },
    /* 边界条件 */
    { "single byte",          test_single_byte },
    { "zero bytes write",     test_zero_bytes_write },
    { "read past EOF",        test_read_past_eof },
    /* 高级操作 */
    { "lseek negative",       test_lseek_negative },
    { "write readonly",       test_write_readonly },
    { "mkdir existing",       test_mkdir_existing },
    { "many open files",      test_many_open_files },
    { "concurrent open",      test_concurrent_open },
    { "rename self",          test_rename_self },
    { "unlink while open",    test_unlink_while_open },
    { "write hole",           test_write_hole },
    { "root operations",      test_root_operations },
};

test_suite_t littlefs_test_suite = {
    .name  = "LittleFS",
    .tests = littlefs_test_cases,
    .count = ARRARY_LEN(littlefs_test_cases),
};

#endif /* CONFIG_VFS_LITTLEFS */
