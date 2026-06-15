
#include <asm/thread_arch.h>
#include <err.h>
#include <util.h>
#if IS_ENABLED(CONFIG_VFS)
#include <vfs.h>
#endif

typedef long (syscall_t)(entry_frame_t *entry);

#define SYSCALL_REBOOT 0
#define SYCALL_OPEN 1
#define SYSCALL_CLOSE 2
#define SYSCALL_READ 3
#define SYSCALL_WRITE 4
#define SYSCALL_LSEEK 5
#define SYSCALL_IOCTL 6
#define SYSCALL_STAT 7
#define SYSCALL_FSTAT 8
#define SYSCALL_LSTAT 9
#define SYSCALL_MKDIR 10
#define SYSCALL_RMDIR 11
#define SYSCALL_UNLINK 12
#define SYSCALL_RENAME 13
#define SYSCALL_MKFIFO 17
#define SYSCALL_THREAD_CREATE 18
#define SYSCALL_THREAD_EXIT 19

/* 从 entry_frame 提取 syscall 参数 */
#define SYSCALL_ARG0(entry) ((entry)->ef_hard.rg0[0])
#define SYSCALL_ARG1(entry) ((entry)->ef_hard.rg0[1])
#define SYSCALL_ARG2(entry) ((entry)->ef_hard.rg0[2])
#define SYSCALL_ARG3(entry) ((entry)->ef_hard.rg0[3])

/* ================================================================
 * 文件操作系统调用实现 (需要 CONFIG_VFS)
 * ================================================================ */

#if IS_ENABLED(CONFIG_VFS)
static long sys_open(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    int flags = (int)SYSCALL_ARG1(entry);
    return vfs_open(path, flags);
}

static long sys_close(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    return vfs_close(fd);
}

static long sys_read(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    uint8_t *buf = (uint8_t *)(umword_t)SYSCALL_ARG1(entry);
    size_t len = (size_t)SYSCALL_ARG2(entry);
    return vfs_read(fd, buf, len);
}

static long sys_write(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    const uint8_t *buf = (const uint8_t *)(umword_t)SYSCALL_ARG1(entry);
    size_t len = (size_t)SYSCALL_ARG2(entry);
    return vfs_write(fd, buf, len);
}

static long sys_lseek(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    off_t offset = (off_t)SYSCALL_ARG1(entry);
    int whence = (int)SYSCALL_ARG2(entry);
    return vfs_lseek(fd, offset, whence);
}

static long sys_ioctl(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    int cmd = (int)SYSCALL_ARG1(entry);
    void *arg = (void *)(umword_t)SYSCALL_ARG2(entry);
    return vfs_ioctl(fd, cmd, arg);
}

static long sys_stat(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_stat(path, buf);
}

static long sys_fstat(entry_frame_t *entry)
{
    int fd = (int)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_fstat(fd, buf);
}

static long sys_lstat(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    struct stat *buf = (struct stat *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_stat(path, buf);
}

static long sys_mkdir(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    return vfs_mkdir(path);
}

static long sys_rmdir(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    return vfs_rmdir(path);
}

static long sys_unlink(entry_frame_t *entry)
{
    const char *path = (const char *)(umword_t)SYSCALL_ARG0(entry);
    return vfs_unlink(path);
}

static long sys_rename(entry_frame_t *entry)
{
    const char *oldpath = (const char *)(umword_t)SYSCALL_ARG0(entry);
    const char *newpath = (const char *)(umword_t)SYSCALL_ARG1(entry);
    return vfs_rename(oldpath, newpath);
}
#else
#define sys_open   NULL
#define sys_close  NULL
#define sys_read   NULL
#define sys_write  NULL
#define sys_lseek  NULL
#define sys_ioctl  NULL
#define sys_stat   NULL
#define sys_fstat  NULL
#define sys_lstat  NULL
#define sys_mkdir  NULL
#define sys_rmdir  NULL
#define sys_unlink NULL
#define sys_rename NULL
#endif /* CONFIG_VFS */

/* ================================================================
 * 系统调用表
 * ================================================================ */

syscall_t *syscall_table[] = {
    NULL,         // 0  SYSCALL_REBOOT
    sys_open,     // 1  SYSCALL_OPEN
    sys_close,    // 2  SYSCALL_CLOSE
    sys_read,     // 3  SYSCALL_READ
    sys_write,    // 4  SYSCALL_WRITE
    sys_lseek,    // 5  SYSCALL_LSEEK
    sys_ioctl,    // 6  SYSCALL_IOCTL
    sys_stat,     // 7  SYSCALL_STAT
    sys_fstat,    // 8  SYSCALL_FSTAT
    sys_lstat,    // 9  SYSCALL_LSTAT
    sys_mkdir,    // 10 SYSCALL_MKDIR
    sys_rmdir,    // 11 SYSCALL_RMDIR
    sys_unlink,   // 12 SYSCALL_UNLINK
    sys_rename,   // 13 SYSCALL_RENAME
    NULL,         // 14
    NULL,         // 15
    NULL,         // 16
    NULL,         // 17 SYSCALL_MKFIFO
    NULL,         // 18 SYSCALL_THREAD_CREATE
    NULL,         // 19 SYSCALL_THREAD_EXIT
};

/* ================================================================
 * 系统调用分发
 * ================================================================ */

void syscall_entry(entry_frame_t *entry)
{
    /* syscall number is in r7 = entry->regs[3] */
    umword_t nr = entry->regs[3];
    long ret = -ENOSYS;

    if (nr < ARRARY_LEN(syscall_table) && syscall_table[nr])
    {
        ret = syscall_table[nr](entry);
    }

    /* 返回值写入 r0 */
    entry->ef_hard.rg0[0] = (umword_t)ret;
}