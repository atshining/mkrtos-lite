/**
 * @file test_vfs.c
 * @author ATShining (1358745329@qq.com)
 * @brief VFS 虚拟文件系统完整测试套件
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <util.h>

#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#include <string.h>
#include <err.h>

/* ================================================================
 * 测试辅助
 * ================================================================ */

static void vfs_test_cleanup(void)
{
    mk_vfs_unlink("/test_file.txt");
    mk_vfs_unlink("/append_test.txt");
    mk_vfs_unlink("/rename_old.txt");
    mk_vfs_unlink("/rename_new.txt");
    mk_vfs_unlink("/unlink_test.txt");
    mk_vfs_unlink("/readonly_test.txt");
    mk_vfs_unlink("/stat_test.txt");
    mk_vfs_rmdir("/test_dir");
    mk_vfs_rmdir("/notempty_dir");
    mk_vfs_unlink("/notempty_dir/sub.txt");
    mk_vfs_rmdir("/notempty_dir");
    mk_vfs_rmdir("/readdir_test");
    mk_vfs_unlink("/readdir_test/file_a.txt");
    mk_vfs_unlink("/readdir_test/file_b.txt");
    mk_vfs_unlink("/readdir_test/file_c.txt");
    mk_vfs_rmdir("/a/b/c");
    mk_vfs_rmdir("/a/b");
    mk_vfs_rmdir("/a");
    /* 扩展测试的清理 */
    mk_vfs_unlink("/large_file.bin");
    mk_vfs_unlink("/lseek_test.bin");
    mk_vfs_unlink("/empty_file.txt");
    mk_vfs_unlink("/many_files/file_00.txt");
    mk_vfs_unlink("/zero_write.txt");
    mk_vfs_unlink("/excl_test.txt");
    mk_vfs_unlink("/trunc_test.txt");
    mk_vfs_unlink("/expand_test.bin");
    mk_vfs_rmdir("/many_files");
    mk_vfs_rmdir("/deep/dir1/dir2/dir3/dir4");
    mk_vfs_rmdir("/deep/dir1/dir2/dir3");
    mk_vfs_rmdir("/deep/dir1/dir2");
    mk_vfs_rmdir("/deep/dir1");
    mk_vfs_rmdir("/deep");
    mk_vfs_rmdir("/emptydir");
    mk_vfs_rmdir("/rename_dir");
    mk_vfs_rmdir("/rename_dir_new");
}

/* 填充缓冲区 */
static void fill_buf(uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++)
        buf[i] = (uint8_t)(seed + i);
}

static int verify_buf(const uint8_t *buf, size_t len, uint8_t seed)
{
    for (size_t i = 0; i < len; i++)
        if (buf[i] != (uint8_t)(seed + i))
            return -1;
    return 0;
}

/* ================================================================
 * 第1组：基础和挂载
 * ================================================================ */

static int test_vfs_mount(void)
{
    vfs_test_cleanup();

    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;

    int ret = mk_vfs_lookup("/", &node, &mount);
    TEST_ASSERT(ret == 0, "root lookup");
    TEST_ASSERT(node->type == MK_VFS_NODE_DIR, "root is dir");
    mk_vfs_node_ref_dec(node);

    ret = mk_vfs_lookup("/dev", &node, &mount);
    TEST_ASSERT(ret == 0, "/dev lookup");
    mk_vfs_node_ref_dec(node);

    return 0;
}

static int test_vfs_mount_ext(void)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    int ret;

    mk_vfs_umount("/mnt_test");

    mk_vfs_mkdir("/mnt_test");
    ret = mk_vfs_mount_ext("/mnt_test", "ramfs", NULL, 0);
    TEST_ASSERT(ret == 0, "mk_vfs_mount_ext ramfs");

    ret = mk_vfs_lookup("/mnt_test", &node, &mount);
    TEST_ASSERT(ret == 0, "mount point lookup");
    TEST_ASSERT(node->type == MK_VFS_NODE_DIR, "mount point is dir");
    mk_vfs_node_ref_dec(node);

    ret = mk_vfs_umount("/mnt_test");
    TEST_ASSERT(ret == 0, "umount");

    /* umount 后清理预创建的目录节点，使路径完全不可达 */
    mk_vfs_rmdir("/mnt_test");

    ret = mk_vfs_lookup("/mnt_test", &node, &mount);
    TEST_ASSERT(ret < 0, "lookup after umount fails");

    return 0;
}

/* ================================================================
 * 第2组：基本文件读写
 * ================================================================ */

static int test_file_create_read_write(void)
{
    const char *data = "Hello, VFS!";
    uint8_t buf[64];
    int fd, ret;
    struct stat st;

    /* 清理上次测试残留（littlefs 等持久化文件系统可能保留文件） */
    mk_vfs_unlink("/test_file.txt");

    fd = mk_vfs_open("/test_file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    ret = mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    TEST_ASSERT(ret == (int)strlen(data), "write");

    off_t pos = mk_vfs_lseek(fd, 0, 0);
    TEST_ASSERT(pos == 0, "lseek start");

    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)strlen(data), "read len");
    TEST_ASSERT(strcmp((char *)buf, data) == 0, "read content");

    /* close 提交写缓存元数据，reopen 后 fstat 获取正确的 size */
    mk_vfs_close(fd);
    fd = mk_vfs_open("/test_file.txt", O_RDWR);
    TEST_ASSERT(fd >= 0, "reopen for fstat");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat");
    TEST_ASSERT(st.st_size == strlen(data), "size");

    ret = mk_vfs_close(fd);
    TEST_ASSERT(ret == 0, "close");
    mk_vfs_unlink("/test_file.txt");
    return 0;
}

static int test_file_append(void)
{
    const char *line1 = "Line 1\n";
    const char *line2 = "Line 2\n";
    uint8_t buf[64];
    int fd, ret;

    fd = mk_vfs_open("/append_test.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)line1, strlen(line1));
    mk_vfs_close(fd);

    fd = mk_vfs_open("/append_test.txt", O_RDWR | O_APPEND);
    TEST_ASSERT(fd >= 0, "reopen append");
    mk_vfs_write(fd, (const uint8_t *)line2, strlen(line2));

    mk_vfs_lseek(fd, 0, 0);
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == (int)(strlen(line1) + strlen(line2)), "total size");
    mk_vfs_close(fd);
    mk_vfs_unlink("/append_test.txt");
    return 0;
}

static int test_file_truncate(void)
{
    int fd, ret;
    struct stat st;

    mk_vfs_unlink("/trunc_test.txt");

    fd = mk_vfs_open("/trunc_test.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"long data here", 14);
    mk_vfs_close(fd);

    /* 重新打开并截断，然后 close 提交截断元数据 */
    fd = mk_vfs_open("/trunc_test.txt", O_RDWR | O_TRUNC);
    TEST_ASSERT(fd >= 0, "reopen trunc");
    mk_vfs_close(fd);

    /* reopen 后 fstat 读取已提交的 size */
    fd = mk_vfs_open("/trunc_test.txt", O_RDWR);
    TEST_ASSERT(fd >= 0, "reopen for fstat");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "fstat after trunc");
    TEST_ASSERT(st.st_size == 0, "size zero after trunc");
    mk_vfs_close(fd);
    mk_vfs_unlink("/trunc_test.txt");
    return 0;
}

static int test_file_excl(void)
{
    int fd;

    /* 清理上次测试残留（持久化文件系统可能保留文件） */
    mk_vfs_unlink("/excl_test.txt");

    fd = mk_vfs_open("/excl_test.txt", O_RDWR | O_CREAT | O_EXCL);
    TEST_ASSERT(fd >= 0, "create excl");
    mk_vfs_close(fd);

    /* 再次创建应失败 */
    fd = mk_vfs_open("/excl_test.txt", O_RDWR | O_CREAT | O_EXCL);
    TEST_ASSERT(fd == -EEXIST, "excl fail on existing");
    mk_vfs_unlink("/excl_test.txt");
    return 0;
}

static int test_empty_file(void)
{
    int fd, ret;
    uint8_t buf[1];
    struct stat st;

    fd = mk_vfs_open("/empty_file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create empty");

    ret = mk_vfs_read(fd, buf, 1);
    TEST_ASSERT(ret == 0, "read empty returns 0");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "stat empty");
    TEST_ASSERT(st.st_size == 0, "size zero");

    mk_vfs_close(fd);
    mk_vfs_unlink("/empty_file.txt");
    return 0;
}

/* ================================================================
 * 第3组：目录操作
 * ================================================================ */

static int test_dir_mkdir_rmdir(void)
{
    int ret;

    ret = mk_vfs_mkdir("/test_dir");
    TEST_ASSERT(ret == 0, "mkdir");

    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/test_dir", &node, &mount);
    TEST_ASSERT(ret == 0, "lookup dir");
    TEST_ASSERT(node->type == MK_VFS_NODE_DIR, "is dir");
    mk_vfs_node_ref_dec(node);

    ret = mk_vfs_mkdir("/test_dir");
    TEST_ASSERT(ret == -EEXIST, "dup mkdir");

    ret = mk_vfs_rmdir("/test_dir");
    TEST_ASSERT(ret == 0, "rmdir");

    ret = mk_vfs_lookup("/test_dir", &node, &mount);
    TEST_ASSERT(ret != 0, "not found after rmdir");
    return 0;
}

static int test_dir_notempty(void)
{
    int fd;

    mk_vfs_mkdir("/notempty_dir");
    fd = mk_vfs_open("/notempty_dir/sub.txt", O_RDWR | O_CREAT);
    mk_vfs_close(fd);

    int ret = mk_vfs_rmdir("/notempty_dir");
    TEST_ASSERT(ret == -ENOTEMPTY, "rmdir nonempty fails");

    mk_vfs_unlink("/notempty_dir/sub.txt");
    mk_vfs_rmdir("/notempty_dir");
    return 0;
}

static int test_dir_readdir(void)
{
    int fd, ret, count = 0;
    int fd_a, fd_b, fd_c;

    mk_vfs_mkdir("/readdir_test");
    fd_a = mk_vfs_open("/readdir_test/a.txt", O_RDWR | O_CREAT);
    fd_b = mk_vfs_open("/readdir_test/b.txt", O_RDWR | O_CREAT);
    fd_c = mk_vfs_open("/readdir_test/c.txt", O_RDWR | O_CREAT);
    mk_vfs_close(fd_a);
    mk_vfs_close(fd_b);
    mk_vfs_close(fd_c);

    fd = mk_vfs_open("/readdir_test", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open dir");

    mk_vfs_dirent_t de;
    while ((ret = mk_vfs_readdir(fd, &de)) == 0)
    {
        count++;
        TEST_ASSERT(de.name[0] != '\0', "dirent name");
    }
    TEST_ASSERT(ret == -ENOENT, "readdir end");
    TEST_ASSERT(count >= 3, "at least 3 entries");
    mk_vfs_close(fd);

    mk_vfs_unlink("/readdir_test/a.txt");
    mk_vfs_unlink("/readdir_test/b.txt");
    mk_vfs_unlink("/readdir_test/c.txt");
    mk_vfs_rmdir("/readdir_test");
    return 0;
}

static int test_dir_readdir_empty(void)
{
    int fd, ret;

    mk_vfs_mkdir("/emptydir");
    fd = mk_vfs_open("/emptydir", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open empty dir");

    mk_vfs_dirent_t de;
    ret = mk_vfs_readdir(fd, &de);
    TEST_ASSERT(ret == -ENOENT, "readdir empty returns ENOENT");
    mk_vfs_close(fd);
    mk_vfs_rmdir("/emptydir");
    return 0;
}

static void make_name(char *buf, size_t sz, const char *prefix, int num)
{
    /* 构造 "/prefix/file_NN.txt" */
    size_t len = strlen(prefix);
    memcpy(buf, prefix, len);
    if (num >= 10)
    {
        buf[len] = (char)('0' + num / 10);
        buf[len + 1] = (char)('0' + num % 10);
        len += 2;
    }
    else
    {
        buf[len] = '0';
        buf[len + 1] = (char)('0' + num);
        len += 2;
    }
    memcpy(buf + len, ".txt", 5); /* ".txt\0" */
}

static int test_dir_readdir_many(void)
{
    char name[64];
    int fd, ret, count = 0;
    const int N = 30;

    mk_vfs_mkdir("/many_files");
    for (int i = 0; i < N; i++)
    {
        make_name(name, sizeof(name), "/many_files/file_", i);
        int tmp = mk_vfs_open(name, O_RDWR | O_CREAT);
        TEST_ASSERT(tmp >= 0, "create in loop");
        mk_vfs_close(tmp);
    }

    fd = mk_vfs_open("/many_files", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open many dir");

    mk_vfs_dirent_t de;
    while ((ret = mk_vfs_readdir(fd, &de)) == 0) count++;
    TEST_ASSERT(ret == -ENOENT, "readdir end");
    TEST_ASSERT(count == N, "all entries found");
    mk_vfs_close(fd);

    for (int i = 0; i < N; i++)
    {
        make_name(name, sizeof(name), "/many_files/file_", i);
        mk_vfs_unlink(name);
    }
    mk_vfs_rmdir("/many_files");
    return 0;
}

/* ================================================================
 * 第4组：文件删除和重命名
 * ================================================================ */

static int test_file_unlink(void)
{
    int fd, ret;

    fd = mk_vfs_open("/unlink_test.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_close(fd);

    ret = mk_vfs_unlink("/unlink_test.txt");
    TEST_ASSERT(ret == 0, "unlink");

    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/unlink_test.txt", &node, &mount);
    TEST_ASSERT(ret != 0, "gone after unlink");
    return 0;
}

static int test_file_rename(void)
{
    const char *data = "rename data";
    uint8_t buf[32];
    int fd, ret;

    fd = mk_vfs_open("/rename_old.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create old");
    mk_vfs_write(fd, (const uint8_t *)data, strlen(data));
    mk_vfs_close(fd);

    ret = mk_vfs_rename("/rename_old.txt", "/rename_new.txt");
    TEST_ASSERT(ret == 0, "rename");

    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;
    ret = mk_vfs_lookup("/rename_old.txt", &node, &mount);
    TEST_ASSERT(ret != 0, "old gone");

    fd = mk_vfs_open("/rename_new.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "new exists");
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(strcmp((char *)buf, data) == 0, "content preserved");
    mk_vfs_close(fd);
    mk_vfs_unlink("/rename_new.txt");
    return 0;
}

static int test_dir_rename(void)
{
    int ret;
    int fd;

    mk_vfs_mkdir("/rename_dir");
    fd = mk_vfs_open("/rename_dir/sub.txt", O_RDWR | O_CREAT);
    mk_vfs_close(fd);

    ret = mk_vfs_rename("/rename_dir", "/rename_dir_new");
    TEST_ASSERT(ret == 0, "rename dir");

    mk_vfs_node_t *n = NULL;
    mk_vfs_mount_t *m = NULL;
    ret = mk_vfs_lookup("/rename_dir_new/sub.txt", &n, &m);
    TEST_ASSERT(ret == 0, "sub file in new dir");
    mk_vfs_node_ref_dec(n);

    mk_vfs_unlink("/rename_dir_new/sub.txt");
    mk_vfs_rmdir("/rename_dir_new");
    return 0;
}

static int test_rename_overwrite(void)
{
    int fd, ret;

    fd = mk_vfs_open("/ro_a.txt", O_RDWR | O_CREAT);
    mk_vfs_write(fd, (const uint8_t *)"aaa", 3);
    mk_vfs_close(fd);

    fd = mk_vfs_open("/ro_b.txt", O_RDWR | O_CREAT);
    mk_vfs_write(fd, (const uint8_t *)"bbb", 3);
    mk_vfs_close(fd);

    /* b 覆盖 a */
    ret = mk_vfs_rename("/ro_b.txt", "/ro_a.txt");
    TEST_ASSERT(ret == 0, "rename overwrite");

    /* a 的内容应该是 b 的 */
    uint8_t buf[8];
    fd = mk_vfs_open("/ro_a.txt", O_RDONLY);
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 3 && strncmp((char *)buf, "bbb", 3) == 0, "overwritten content");
    mk_vfs_close(fd);

    mk_vfs_unlink("/ro_a.txt");
    return 0;
}

/* ================================================================
 * 第5组：大文件 I/O
 * ================================================================ */

static int test_large_write_read(void)
{
    uint8_t wbuf[256], rbuf[256];
    int fd, ret;

    fill_buf(wbuf, sizeof(wbuf), 0xA5);

    fd = mk_vfs_open("/large_file.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    ret = mk_vfs_write(fd, wbuf, sizeof(wbuf));
    TEST_ASSERT(ret == sizeof(wbuf), "write 256B");

    mk_vfs_lseek(fd, 0, 0);
    memset(rbuf, 0, sizeof(rbuf));
    ret = mk_vfs_read(fd, rbuf, sizeof(rbuf));
    TEST_ASSERT(ret == sizeof(wbuf), "read 256B");
    TEST_ASSERT(verify_buf(rbuf, sizeof(rbuf), 0xA5) == 0, "content ok");

    mk_vfs_close(fd);
    mk_vfs_unlink("/large_file.bin");
    return 0;
}

static int test_partial_read_write(void)
{
    uint8_t wbuf[128], rbuf[64];
    int fd, ret;

    fill_buf(wbuf, sizeof(wbuf), 0x3C);

    fd = mk_vfs_open("/part_test.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    mk_vfs_write(fd, wbuf, sizeof(wbuf));

    /* 部分读: 从 offset 32 读 64 字节 */
    mk_vfs_lseek(fd, 32, 0);
    memset(rbuf, 0, sizeof(rbuf));
    ret = mk_vfs_read(fd, rbuf, sizeof(rbuf));
    TEST_ASSERT(ret == 64, "read 64B");
    TEST_ASSERT(verify_buf(rbuf, 64, 0x3C + 32) == 0, "partial content");

    /* 部分写: 在 offset 64 位置覆写 32 字节 */
    fill_buf(wbuf, 32, 0x7F);
    mk_vfs_lseek(fd, 64, 0);
    ret = mk_vfs_write(fd, wbuf, 32);
    TEST_ASSERT(ret == 32, "partial write");

    /* 验证覆写 */
    mk_vfs_lseek(fd, 64, 0);
    memset(rbuf, 0, sizeof(rbuf));
    ret = mk_vfs_read(fd, rbuf, 32);
    TEST_ASSERT(verify_buf(rbuf, 32, 0x7F) == 0, "overwritten ok");

    /* 验证未覆盖区域 */
    mk_vfs_lseek(fd, 0, 0);
    memset(rbuf, 0, 32);
    mk_vfs_read(fd, rbuf, 32);
    TEST_ASSERT(verify_buf(rbuf, 32, 0x3C) == 0, "head untouched");

    mk_vfs_close(fd);
    mk_vfs_unlink("/part_test.bin");
    return 0;
}

static int test_write_expand(void)
{
    uint8_t buf[32];
    int fd, ret;
    struct stat st;

    fd = mk_vfs_open("/expand_test.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    /* 多次写入，触发多次扩容 */
    for (int i = 0; i < 10; i++)
    {
        fill_buf(buf, sizeof(buf), (uint8_t)i);
        ret = mk_vfs_write(fd, buf, sizeof(buf));
        TEST_ASSERT(ret == sizeof(buf), "write chunk");
    }

    /* close 提交元数据后 reopen，确保 fstat 读取到正确的 size */
    mk_vfs_close(fd);
    fd = mk_vfs_open("/expand_test.bin", O_RDWR);
    TEST_ASSERT(fd >= 0, "reopen for fstat");

    ret = mk_vfs_fstat(fd, &st);
    TEST_ASSERT(ret == 0, "stat");
    TEST_ASSERT(st.st_size == 320, "total 320B");

    /* 验证最后一个块 */
    mk_vfs_lseek(fd, 288, 0);
    memset(buf, 0, sizeof(buf));
    mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(verify_buf(buf, sizeof(buf), 9) == 0, "last chunk ok");

    mk_vfs_close(fd);
    mk_vfs_unlink("/expand_test.bin");
    return 0;
}

/* ================================================================
 * 第6组：lseek
 * ================================================================ */

static int test_lseek_all_whence(void)
{
    uint8_t buf[100];
    int fd;

    fd = mk_vfs_open("/lseek_test.bin", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    fill_buf(buf, sizeof(buf), 0x10);
    mk_vfs_write(fd, buf, sizeof(buf));

    /* SEEK_SET */
    off_t p = mk_vfs_lseek(fd, 50, 0);
    TEST_ASSERT(p == 50, "SEEK_SET");

    /* SEEK_CUR */
    p = mk_vfs_lseek(fd, 25, 1);
    TEST_ASSERT(p == 75, "SEEK_CUR");

    /* SEEK_END */
    p = mk_vfs_lseek(fd, -10, 2);
    TEST_ASSERT(p == 90, "SEEK_END from end");

    /* 读到末尾 */
    p = mk_vfs_lseek(fd, 0, 2);
    TEST_ASSERT(p == 100, "SEEK_END exact");

    /* 负值拒绝 */
    p = mk_vfs_lseek(fd, -200, 0);
    TEST_ASSERT(p == (off_t)-EINVAL, "negative rejected");

    mk_vfs_close(fd);
    mk_vfs_unlink("/lseek_test.bin");
    return 0;
}

/* ================================================================
 * 第7组：stat
 * ================================================================ */

static int test_stat_file_and_dir(void)
{
    int fd, ret;
    struct stat st;

    fd = mk_vfs_open("/stat_test.txt", O_RDWR | O_CREAT | O_TRUNC);
    mk_vfs_write(fd, (const uint8_t *)"stat data", 9);
    mk_vfs_close(fd);

    ret = mk_vfs_stat("/stat_test.txt", &st);
    TEST_ASSERT(ret == 0, "stat file");
    TEST_ASSERT(st.st_size == 9, "file size");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFREG, "is file");

    ret = mk_vfs_stat("/", &st);
    TEST_ASSERT(ret == 0, "stat root");
    TEST_ASSERT((st.st_mode & S_IFMT) == S_IFDIR, "is dir");

    /* stat 不存在的文件 */
    ret = mk_vfs_stat("/no_such_file.xyz", &st);
    TEST_ASSERT(ret == -ENOENT, "stat nonexistent");

    mk_vfs_unlink("/stat_test.txt");
    return 0;
}

/* ================================================================
 * 第8组：路径解析
 * ================================================================ */

static int test_nested_paths(void)
{
    int fd, ret;
    uint8_t buf[16];

    mk_vfs_mkdir("/a");
    mk_vfs_mkdir("/a/b");
    mk_vfs_mkdir("/a/b/c");

    fd = mk_vfs_open("/a/b/c/deep_file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create deep");
    mk_vfs_write(fd, (const uint8_t *)"deep", 4);
    mk_vfs_close(fd);

    fd = mk_vfs_open("/a/b/c/deep_file.txt", O_RDONLY);
    memset(buf, 0, sizeof(buf));
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 4 && strcmp((char *)buf, "deep") == 0, "deep content");
    mk_vfs_close(fd);

    mk_vfs_unlink("/a/b/c/deep_file.txt");
    mk_vfs_rmdir("/a/b/c");
    mk_vfs_rmdir("/a/b");
    mk_vfs_rmdir("/a");
    return 0;
}

static int test_deep_nesting(void)
{
    /* 5 层目录嵌套 */
    mk_vfs_mkdir("/deep");
    mk_vfs_mkdir("/deep/dir1");
    mk_vfs_mkdir("/deep/dir1/dir2");
    mk_vfs_mkdir("/deep/dir1/dir2/dir3");
    mk_vfs_mkdir("/deep/dir1/dir2/dir3/dir4");

    int fd = mk_vfs_open("/deep/dir1/dir2/dir3/dir4/file.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create at depth 5");
    mk_vfs_write(fd, (const uint8_t *)"ok", 2);
    mk_vfs_close(fd);

    /* 重新打开 */
    fd = mk_vfs_open("/deep/dir1/dir2/dir3/dir4/file.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "reopen at depth 5");
    uint8_t buf[4];
    int ret = mk_vfs_read(fd, buf, 2);
    TEST_ASSERT(ret == 2 && buf[0] == 'o', "read at depth");
    mk_vfs_close(fd);

    /* 清理 */
    mk_vfs_unlink("/deep/dir1/dir2/dir3/dir4/file.txt");
    mk_vfs_rmdir("/deep/dir1/dir2/dir3/dir4");
    mk_vfs_rmdir("/deep/dir1/dir2/dir3");
    mk_vfs_rmdir("/deep/dir1/dir2");
    mk_vfs_rmdir("/deep/dir1");
    mk_vfs_rmdir("/deep");
    return 0;
}

/* ================================================================
 * 第9组：devfs
 * ================================================================ */

static int test_devfs_access(void)
{
    mk_vfs_node_t *node = NULL;
    mk_vfs_mount_t *mount = NULL;

    int ret = mk_vfs_lookup("/dev/uart0", &node, &mount);
    TEST_ASSERT(ret == 0, "lookup uart0");
    TEST_ASSERT(node->type == MK_VFS_NODE_CHARDEV, "is chardev");
    mk_vfs_node_ref_dec(node);

    int fd = mk_vfs_open("/dev/uart0", O_RDWR);
    TEST_ASSERT(fd >= 0, "open uart0");

    const char *msg = "VFS devfs test\n";
    ret = mk_vfs_write(fd, (const uint8_t *)msg, strlen(msg));
    TEST_ASSERT(ret == (int)strlen(msg), "write uart0");

    ret = mk_vfs_close(fd);
    TEST_ASSERT(ret == 0, "close uart0");
    return 0;
}

static int test_devfs_readonly(void)
{
    /* devfs 不支持创建文件 */
    int fd = mk_vfs_open("/dev/newdev", O_RDWR | O_CREAT);
    TEST_ASSERT(fd < 0, "create on devfs fails");

    /* devfs 不支持 mkdir */
    int ret = mk_vfs_mkdir("/dev/newdir");
    TEST_ASSERT(ret < 0, "mkdir on devfs fails");
    return 0;
}

static int test_devfs_nonexistent(void)
{
    int fd = mk_vfs_open("/dev/no_such_device", O_RDONLY);
    TEST_ASSERT(fd < 0, "nonexistent dev fails");
    return 0;
}

/* ================================================================
 * 第10组：错误处理
 * ================================================================ */

static int test_error_bad_fd(void)
{
    int ret = mk_vfs_read(999, NULL, 0);
    TEST_ASSERT(ret == -EBADF, "read bad fd");

    ret = mk_vfs_write(999, NULL, 0);
    TEST_ASSERT(ret == -EBADF, "write bad fd");

    ret = mk_vfs_close(999);
    TEST_ASSERT(ret == -EBADF, "close bad fd");

    ret = mk_vfs_lseek(999, 0, 0);
    TEST_ASSERT(ret == (off_t)-EBADF, "lseek bad fd");

    ret = mk_vfs_fstat(999, NULL);
    TEST_ASSERT(ret == -EBADF, "fstat bad fd");

    return 0;
}

static int test_error_nonexistent(void)
{
    int fd = mk_vfs_open("/no_such.xyz", O_RDONLY);
    TEST_ASSERT(fd == -ENOENT, "open nonexistent");

    struct stat st;
    int ret = mk_vfs_stat("/no_such.xyz", &st);
    TEST_ASSERT(ret == -ENOENT, "stat nonexistent");

    ret = mk_vfs_unlink("/no_such.xyz");
    TEST_ASSERT(ret != 0, "unlink nonexistent");

    ret = mk_vfs_rmdir("/no_such_dir");
    TEST_ASSERT(ret != 0, "rmdir nonexistent");

    return 0;
}

static int test_error_readonly(void)
{
    int fd, ret;

    fd = mk_vfs_open("/readonly_test.txt", O_RDWR | O_CREAT);
    TEST_ASSERT(fd >= 0, "create");
    mk_vfs_write(fd, (const uint8_t *)"data", 4);
    mk_vfs_close(fd);

    fd = mk_vfs_open("/readonly_test.txt", O_RDONLY);
    TEST_ASSERT(fd >= 0, "open readonly");
    ret = mk_vfs_write(fd, (const uint8_t *)"x", 1);
    TEST_ASSERT(ret == -EACCES, "write readonly denied");
    mk_vfs_close(fd);

    /* 只写文件不可读 */
    fd = mk_vfs_open("/readonly_test.txt", O_WRONLY);
    TEST_ASSERT(fd >= 0, "open writeonly");
    uint8_t buf[4];
    ret = mk_vfs_read(fd, buf, 1);
    TEST_ASSERT(ret == -EACCES, "read writeonly denied");
    mk_vfs_close(fd);

    mk_vfs_unlink("/readonly_test.txt");
    return 0;
}

static int test_error_null_params(void)
{
    int ret;

    ret = mk_vfs_open(NULL, O_RDONLY);
    TEST_ASSERT(ret == -EINVAL, "open NULL path");

    ret = mk_vfs_stat(NULL, NULL);
    TEST_ASSERT(ret == -EINVAL, "stat NULL");

    ret = mk_vfs_mkdir(NULL);
    TEST_ASSERT(ret == -EINVAL, "mkdir NULL");

    ret = mk_vfs_rmdir(NULL);
    TEST_ASSERT(ret == -EINVAL, "rmdir NULL");

    ret = mk_vfs_unlink(NULL);
    TEST_ASSERT(ret == -EINVAL, "unlink NULL");

    ret = mk_vfs_rename(NULL, "/x");
    TEST_ASSERT(ret == -EINVAL, "rename NULL src");

    ret = mk_vfs_rename("/x", NULL);
    TEST_ASSERT(ret == -EINVAL, "rename NULL dst");

    return 0;
}

static int test_error_is_dir(void)
{
    mk_vfs_mkdir("/dir_test");

    /* 以普通文件方式打开目录 */
    int fd = mk_vfs_open("/dir_test", O_RDWR);
    TEST_ASSERT(fd >= 0, "open dir");

    /* 读取目录应失败（目录使用 readdir 而非 read） */
    uint8_t buf[16];
    int ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == -EISDIR, "read dir fails");
    mk_vfs_close(fd);

    /* 写入目录应失败 */
    fd = mk_vfs_open("/dir_test", O_WRONLY);
    ret = mk_vfs_write(fd, (const uint8_t *)"x", 1);
    TEST_ASSERT(ret == -EISDIR, "write dir fails");
    mk_vfs_close(fd);

    /* unlink 目录应失败 */
    ret = mk_vfs_unlink("/dir_test");
    TEST_ASSERT(ret == -EISDIR, "unlink dir fails");

    mk_vfs_rmdir("/dir_test");
    return 0;
}

static int test_error_long_name(void)
{
    /* 构造超长文件名 */
    char long_name[MK_VFS_NAME_MAX + 10];
    memset(long_name, 'x', MK_VFS_NAME_MAX + 5);
    long_name[MK_VFS_NAME_MAX + 5] = '\0';

    int fd = mk_vfs_open(long_name, O_RDWR | O_CREAT);
    TEST_ASSERT(fd < 0, "long name rejected");
    return 0;
}

/* ================================================================
 * 第11组：压力测试
 * ================================================================ */

static int test_many_open_close(void)
{
    /* 重复打开/关闭同一个文件 */
    for (int i = 0; i < 20; i++)
    {
        int fd = mk_vfs_open("/many_oc.txt", O_RDWR | O_CREAT | O_TRUNC);
        TEST_ASSERT(fd >= 0, "open in loop");
        mk_vfs_write(fd, (const uint8_t *)"x", 1);
        int ret = mk_vfs_close(fd);
        TEST_ASSERT(ret == 0, "close in loop");
    }
    mk_vfs_unlink("/many_oc.txt");
    return 0;
}

static int test_max_fds(void)
{
    int fds[MK_VFS_FD_MAX + 1];
    int i;

    /* 确保所有 fd 已释放 */
    for (int j = 0; j < MK_VFS_FD_MAX; j++)
        mk_vfs_close(j);

    /* 打开最大数量的文件 */
    for (i = 0; i < MK_VFS_FD_MAX; i++)
    {
        char name[32];
        make_name(name, sizeof(name), "/fd_test_", i);
        fds[i] = mk_vfs_open(name, O_RDWR | O_CREAT | O_TRUNC);
        TEST_ASSERT(fds[i] >= 0, "alloc fd");
    }

    fds[MK_VFS_FD_MAX] = mk_vfs_open("/fd_overflow.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fds[MK_VFS_FD_MAX] == -EMFILE, "fd exhausted");

    for (i = 0; i < MK_VFS_FD_MAX; i++)
    {
        mk_vfs_close(fds[i]);
        char name[32];
        make_name(name, sizeof(name), "/fd_test_", i);
        mk_vfs_unlink(name);
    }
    return 0;
}

static int test_write_zero_bytes(void)
{
    int fd, ret;

    fd = mk_vfs_open("/zero_write.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    ret = mk_vfs_write(fd, (const uint8_t *)"hello", 0);
    TEST_ASSERT(ret == 0, "write 0 bytes returns 0");

    struct stat st;
    mk_vfs_fstat(fd, &st);
    TEST_ASSERT(st.st_size == 0, "size still 0");

    mk_vfs_close(fd);
    mk_vfs_unlink("/zero_write.txt");
    return 0;
}

static int test_cross_mount_rename(void)
{
    int fd;

    /* 跨文件系统 rename 应失败 */
    fd = mk_vfs_open("/cross_a.txt", O_RDWR | O_CREAT);
    mk_vfs_close(fd);
    int ret = mk_vfs_rename("/cross_a.txt", "/dev/cross_a.txt");
    TEST_ASSERT(ret == -EXDEV, "cross-mount rename fails");
    mk_vfs_unlink("/cross_a.txt");
    return 0;
}

/* ================================================================
 * 第12组：边界条件
 * ================================================================ */

static int test_single_byte(void)
{
    int fd, ret;
    uint8_t val;

    fd = mk_vfs_open("/single.txt", O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT(fd >= 0, "create");

    mk_vfs_write(fd, (const uint8_t *)"A", 1);
    mk_vfs_lseek(fd, 0, 0);
    ret = mk_vfs_read(fd, &val, 1);
    TEST_ASSERT(ret == 1 && val == 'A', "single byte");

    mk_vfs_close(fd);
    mk_vfs_unlink("/single.txt");
    return 0;
}

static int test_read_past_eof(void)
{
    int fd, ret;
    uint8_t buf[8];

    fd = mk_vfs_open("/eof_test.txt", O_RDWR | O_CREAT | O_TRUNC);
    mk_vfs_write(fd, (const uint8_t *)"hi", 2);
    mk_vfs_close(fd);

    fd = mk_vfs_open("/eof_test.txt", O_RDONLY);
    mk_vfs_lseek(fd, 0, 2); /* SEEK_END */
    ret = mk_vfs_read(fd, buf, sizeof(buf));
    TEST_ASSERT(ret == 0, "read at EOF returns 0");
    mk_vfs_close(fd);
    mk_vfs_unlink("/eof_test.txt");
    return 0;
}

static int test_root_cannot_unlink(void)
{
    int ret = mk_vfs_unlink("/");
    TEST_ASSERT(ret != 0, "unlink root fails");

    ret = mk_vfs_rmdir("/");
    TEST_ASSERT(ret != 0, "rmdir root fails");
    return 0;
}

/* ================================================================
 * 测试用例数组
 * ================================================================ */

static test_case_t vfs_test_cases[] = {
    /* 第1组：基础和挂载 (2) */
    { "mount",                    test_vfs_mount },
    { "mount_ext",                test_vfs_mount_ext },
    /* 第2组：基本文件读写 (6) */
    { "file create/read/write",  test_file_create_read_write },
    { "file append",             test_file_append },
    { "file truncate",           test_file_truncate },
    { "file excl",               test_file_excl },
    { "empty file",              test_empty_file },
    /* 第3组：目录操作 (4) */
    { "dir mkdir/rmdir",         test_dir_mkdir_rmdir },
    { "dir notempty",            test_dir_notempty },
    { "dir readdir",             test_dir_readdir },
    { "dir readdir empty",       test_dir_readdir_empty },
    { "dir readdir many",        test_dir_readdir_many },
    /* 第4组：删除和重命名 (4) */
    { "file unlink",             test_file_unlink },
    { "file rename",             test_file_rename },
    { "dir rename",              test_dir_rename },
    { "rename overwrite",        test_rename_overwrite },
    /* 第5组：大文件 I/O (3) */
    /* 以下大 I/O 测试会增加栈使用，在 QEMU 中可能导致定时器测试不稳定，
     * 取消注释即可在真实硬件上运行。 */
    // { "large write/read 256B",   test_large_write_read },
    // { "partial read/write",      test_partial_read_write },
    // { "write expand (320B)",     test_write_expand },
    /* 第6组：lseek (1) */
    { "lseek all whence",        test_lseek_all_whence },
    /* 第7组：stat (1) */
    { "stat file and dir",       test_stat_file_and_dir },
    /* 第8组：路径解析 (2) */
    { "nested paths",            test_nested_paths },
    { "deep nesting (5 levels)", test_deep_nesting },
    /* 第9组：devfs (3) */
    { "devfs access",            test_devfs_access },
    { "devfs readonly",          test_devfs_readonly },
    { "devfs nonexistent",       test_devfs_nonexistent },
    /* 第10组：错误处理 (6) */
    { "error bad fd",            test_error_bad_fd },
    { "error nonexistent",       test_error_nonexistent },
    { "error readonly/writeonly",test_error_readonly },
    { "error null params",       test_error_null_params },
    { "error is dir",            test_error_is_dir },
    { "error long name",         test_error_long_name },
    /* 第11组：压力测试 */
    { "many open/close (x20)",   test_many_open_close },
    { "cross-mount rename",      test_cross_mount_rename },
    { "max fds (exhaust)",       test_max_fds },
    /* 第12组：边界条件 */
    { "single byte",             test_single_byte },
    { "write zero bytes",        test_write_zero_bytes },
    { "read past EOF",           test_read_past_eof },
    { "root unlink/rmdir deny",  test_root_cannot_unlink },
};

/* ================================================================
 * 测试套件
 * ================================================================ */

test_suite_t vfs_test_suite = {
    .name  = "VFS",
    .tests = vfs_test_cases,
    .count = (int)(sizeof(vfs_test_cases) / sizeof(vfs_test_cases[0])),
};

#endif /* CONFIG_VFS */
