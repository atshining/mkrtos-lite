/**
 * @file test_syscall_fs.c
 * @brief 文件/目录操作系统调用正常路径测试
 *
 * 测试基于 ramfs (/) 的文件和目录操作。
 * 每个测试用例自清理（开头 unlink/rmdir 清理残留文件）。
 */

#include "test_fw.h"
#include <string.h>

/* 测试用路径 (ramfs, / 下) */
#define TFILE  "/_tfile.txt"
#define TFILE2 "/_tfile2.txt"
#define TDIR   "/_tdir"
#define TDIR2  "/_tdir2"
#define TSUB   "/_tdir/_sub"
#define TWRT   "Hello VFS! This is a test."

static void cleanup_fs(void)
{
    test_cleanup_fds();
    unlink(TFILE);
    unlink(TFILE2);
    rmdir(TSUB);
    rmdir(TDIR);
    rmdir(TDIR2);
}

/* ---------- open / create ---------- */

static int test_open_create_trunc(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open O_CREAT|O_TRUNC");
    close(fd);
    return 0;
}

static int test_open_existing(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create file");
    close(fd);

    fd = open(TFILE, O_RDWR);
    TEST_ASSERT_OK(fd, "open existing file");
    close(fd);
    return 0;
}

static int test_open_rdonly(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create file");
    close(fd);

    fd = open(TFILE, O_RDONLY);
    TEST_ASSERT_OK(fd, "open O_RDONLY");
    close(fd);
    return 0;
}

static int test_open_excl(void)
{
    cleanup_fs();
    /* O_EXCL with O_CREAT: fail if file exists */
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create file");
    close(fd);

    fd = open(TFILE, O_RDWR | O_CREAT | O_EXCL);
    TEST_ASSERT(fd < 0, "O_EXCL should fail on existing file");
    TEST_ASSERT(errno == EEXIST, "errno should be EEXIST");
    return 0;
}

/* ---------- write / read ---------- */

static int test_write_read_verify(void)
{
    cleanup_fs();
    char buf[64];
    const char *msg = TWRT;
    int len = strlen(msg);

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open");

    int wret = write(fd, msg, len);
    TEST_ASSERT_EQ(wret, len, "write");

    /* lseek 回开头 */
    off_t pos = lseek(fd, 0, SEEK_SET);
    TEST_ASSERT_EQ(pos, 0, "lseek to 0");

    int rret = read(fd, buf, len);
    TEST_ASSERT_EQ(rret, len, "read");
    TEST_ASSERT(memcmp(buf, msg, len) == 0, "data match");

    close(fd);
    return 0;
}

/* ---------- close ---------- */

static int test_close_valid(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open");
    int ret = close(fd);
    TEST_ASSERT_EQ(ret, 0, "close returns 0");

    /* 关闭后再读应失败 */
    char buf[4];
    errno = 0;
    int rret = read(fd, buf, 1);
    TEST_ASSERT(rret < 0, "read after close should fail");
    TEST_ASSERT(errno == EBADF, "errno should be EBADF");
    return 0;
}

/* ---------- lseek ---------- */

static int test_lseek_set(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open");

    /* 写 100 字节 */
    char buf[100];
    memset(buf, 'A', sizeof(buf));
    write(fd, buf, sizeof(buf));

    off_t pos = lseek(fd, 50, SEEK_SET);
    TEST_ASSERT_EQ(pos, 50, "lseek SEEK_SET to 50");

    close(fd);
    return 0;
}

static int test_lseek_cur(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open");

    char buf[100];
    memset(buf, 'B', sizeof(buf));
    write(fd, buf, sizeof(buf));

    lseek(fd, 20, SEEK_SET);
    off_t pos = lseek(fd, 10, SEEK_CUR);
    TEST_ASSERT_EQ(pos, 30, "lseek SEEK_CUR");

    close(fd);
    return 0;
}

static int test_lseek_end(void)
{
    cleanup_fs();
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "open");

    char buf[64];
    memset(buf, 'C', sizeof(buf));
    write(fd, buf, sizeof(buf));

    off_t pos = lseek(fd, 0, SEEK_END);
    TEST_ASSERT_EQ(pos, 64, "lseek SEEK_END");

    close(fd);
    return 0;
}

/* ---------- append ---------- */

static int test_append(void)
{
    cleanup_fs();
    char buf[20];

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");
    write(fd, "AAAA", 4);
    close(fd);

    fd = open(TFILE, O_RDWR | O_APPEND);
    TEST_ASSERT_OK(fd, "open O_APPEND");
    write(fd, "BBBB", 4);
    close(fd);

    fd = open(TFILE, O_RDONLY);
    read(fd, buf, 8);
    TEST_ASSERT(memcmp(buf, "AAAABBBB", 8) == 0, "append: data match");
    close(fd);
    return 0;
}

/* ---------- truncate ---------- */

static int test_truncate(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");
    write(fd, "Long data here", 14);
    close(fd);

    /* 以 O_TRUNC 重新打开，然后 close 提交截断后再 reopen 检查 */
    fd = open(TFILE, O_RDWR | O_TRUNC);
    TEST_ASSERT_OK(fd, "re-open with O_TRUNC");
    close(fd);

    fd = open(TFILE, O_RDWR);
    TEST_ASSERT_OK(fd, "re-open for fstat");

    struct stat st;
    int ret = fstat(fd, &st);
    TEST_ASSERT_EQ(ret, 0, "fstat");
    TEST_ASSERT_EQ(st.st_size, 0, "size should be 0 after truncate");

    close(fd);
    return 0;
}

/* ---------- mkdir / rmdir ---------- */

static int test_mkdir_rmdir(void)
{
    cleanup_fs();

    int ret = mkdir(TDIR);
    TEST_ASSERT_EQ(ret, 0, "mkdir");

    ret = rmdir(TDIR);
    TEST_ASSERT_EQ(ret, 0, "rmdir");
    return 0;
}

static int test_mkdir_existing(void)
{
    cleanup_fs();

    int ret = mkdir(TDIR);
    TEST_ASSERT_EQ(ret, 0, "first mkdir");

    ret = mkdir(TDIR);
    TEST_ASSERT(ret < 0, "second mkdir should fail");
    TEST_ASSERT(errno == EEXIST, "errno should be EEXIST");

    rmdir(TDIR);
    return 0;
}

static int test_rmdir_nonexistent(void)
{
    cleanup_fs();

    int ret = rmdir(TDIR);
    TEST_ASSERT(ret < 0, "rmdir nonexistent should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

static int test_rmdir_notempty(void)
{
    cleanup_fs();

    mkdir(TDIR);
    /* 在目录中创建文件 */
    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    /* 注: 这里在 / 下创建文件，不是 /_tdir 下。简化处理，直接放 /_tdir/_sub 文件 */
    close(fd);
    unlink(TFILE);

    /* 创建子目录 */
    mkdir(TSUB);

    int ret = rmdir(TDIR);
    TEST_ASSERT(ret < 0, "rmdir not-empty should fail");
    TEST_ASSERT(errno == ENOTEMPTY, "errno should be ENOTEMPTY");

    rmdir(TSUB);
    rmdir(TDIR);
    return 0;
}

static int test_rmdir_file(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create file");
    close(fd);

    /* rmdir 普通文件应该失败 */
    int ret = rmdir(TFILE);
    TEST_ASSERT(ret < 0, "rmdir file should fail");
    TEST_ASSERT(errno == ENOTDIR, "errno should be ENOTDIR");

    unlink(TFILE);
    return 0;
}

/* ---------- unlink ---------- */

static int test_unlink(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");
    close(fd);

    int ret = unlink(TFILE);
    TEST_ASSERT_EQ(ret, 0, "unlink");

    /* 再次打开应失败 */
    fd = open(TFILE, O_RDONLY);
    TEST_ASSERT(fd < 0, "open after unlink should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

static int test_unlink_nonexistent(void)
{
    cleanup_fs();

    int ret = unlink(TFILE);
    TEST_ASSERT(ret < 0, "unlink nonexistent should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

/* ---------- rename ---------- */

static int test_rename(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    TEST_ASSERT_OK(fd, "create");
    write(fd, "rename_test", 11);
    close(fd);

    int ret = rename(TFILE, TFILE2);
    TEST_ASSERT_EQ(ret, 0, "rename");

    /* 旧名不存在 */
    fd = open(TFILE, O_RDONLY);
    TEST_ASSERT(fd < 0, "old name should not exist");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");

    /* 新名存在且有正确内容 */
    fd = open(TFILE2, O_RDONLY);
    TEST_ASSERT_OK(fd, "new name should exist");
    char buf[16];
    read(fd, buf, 11);
    TEST_ASSERT(memcmp(buf, "rename_test", 11) == 0, "content match");
    close(fd);

    unlink(TFILE2);
    return 0;
}

static int test_rename_overwrite(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    write(fd, "first", 5);
    close(fd);

    fd = open(TFILE2, O_RDWR | O_CREAT | O_TRUNC);
    write(fd, "second", 6);
    close(fd);

    /* rename 覆盖 TFILE2 */
    int ret = rename(TFILE, TFILE2);
    TEST_ASSERT_EQ(ret, 0, "rename overwrite");

    /* 旧名不存在 */
    fd = open(TFILE, O_RDONLY);
    TEST_ASSERT(fd < 0, "old name should be gone");

    /* 新名内容为旧文件内容 */
    fd = open(TFILE2, O_RDONLY);
    char buf[10];
    read(fd, buf, 5);
    TEST_ASSERT(memcmp(buf, "first", 5) == 0, "content should be 'first'");
    close(fd);

    unlink(TFILE2);
    return 0;
}

/* ---------- stat / fstat ---------- */

static int test_stat_file(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    write(fd, "stat_test", 9);
    close(fd);

    struct stat st;
    int ret = stat(TFILE, &st);
    TEST_ASSERT_EQ(ret, 0, "stat");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFREG,
                    "should be regular file, st_mode=0x%x", st.st_mode);
    TEST_ASSERT_EQ(st.st_size, 9, "size should be 9");

    unlink(TFILE);
    return 0;
}

static int test_fstat_file(void)
{
    cleanup_fs();

    int fd = open(TFILE, O_RDWR | O_CREAT | O_TRUNC);
    write(fd, "fstat_test", 10);
    /* close 提交写缓存元数据后再 reopen 检查 size */
    close(fd);

    fd = open(TFILE, O_RDWR);
    TEST_ASSERT_OK(fd, "re-open for fstat");

    struct stat st;
    int ret = fstat(fd, &st);
    TEST_ASSERT_EQ(ret, 0, "fstat");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFREG,
                    "should be regular file");
    TEST_ASSERT_EQ(st.st_size, 10, "size should be 10");

    close(fd);
    unlink(TFILE);
    return 0;
}

static int test_stat_nonexistent(void)
{
    cleanup_fs();

    struct stat st;
    int ret = stat("/_nonexistent_xyz", &st);
    TEST_ASSERT(ret < 0, "stat nonexistent should fail");
    TEST_ASSERT(errno == ENOENT, "errno should be ENOENT");
    return 0;
}

static int test_stat_root(void)
{
    cleanup_fs();

    struct stat st;
    int ret = stat("/", &st);
    TEST_ASSERT_EQ(ret, 0, "stat /");
    TEST_ASSERT_FMT((st.st_mode & S_IFMT) == S_IFDIR,
                    "root should be a directory, st_mode=0x%x", st.st_mode);
    return 0;
}

/* ---------- 套件 ---------- */

static const test_case_t s_tests_fs[] = {
    TEST_CASE(test_open_create_trunc),
    TEST_CASE(test_open_existing),
    TEST_CASE(test_open_rdonly),
    TEST_CASE(test_open_excl),
    TEST_CASE(test_write_read_verify),
    TEST_CASE(test_close_valid),
    TEST_CASE(test_lseek_set),
    TEST_CASE(test_lseek_cur),
    TEST_CASE(test_lseek_end),
    TEST_CASE(test_append),
    TEST_CASE(test_truncate),
    TEST_CASE(test_mkdir_rmdir),
    TEST_CASE(test_mkdir_existing),
    TEST_CASE(test_rmdir_nonexistent),
    TEST_CASE(test_rmdir_notempty),
    TEST_CASE(test_rmdir_file),
    TEST_CASE(test_unlink),
    TEST_CASE(test_unlink_nonexistent),
    TEST_CASE(test_rename),
    TEST_CASE(test_rename_overwrite),
    TEST_CASE(test_stat_file),
    TEST_CASE(test_fstat_file),
    TEST_CASE(test_stat_nonexistent),
    TEST_CASE(test_stat_root),
};

const test_suite_t g_suite_fs = {
    .name  = "File System Syscalls",
    .tests = s_tests_fs,
    .count = sizeof(s_tests_fs) / sizeof(s_tests_fs[0]),
};
