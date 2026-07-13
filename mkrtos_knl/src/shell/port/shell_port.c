/**
 * @file shell_port.c
 * @brief MKRTOS 平台的 Letter Shell 移植层
 *
 * 提供 shell 所需的 I/O 回调、VFS 文件系统命令、系统信息命令。
 *
 * @copyright Copyright (c) 2024
 */

#include "shell.h"
#include <chardev.h>
#include <blkdev.h>
#include <boot_info.h>
#include <console.h>
#include <arch.h>
#if IS_ENABLED(CONFIG_KNL_TEST)
#include <test.h>
#endif
#if IS_ENABLED(CONFIG_RTC)
#include <rtc.h>
#endif
#include <vfs.h>
#include <fcntl.h>
#include <kmem.h>
#include <string.h>
#include <sync_name.h>
#include <ref.h>
#include <thread.h>
#include <task.h>
#if IS_ENABLED(CONFIG_THREAD_STAT)
#include <wait.h>
#include <poll.h>
#endif
#if IS_ENABLED(CONFIG_YMODEM)
#include <ymodem.h>
#endif

/* ================================================================
 *  Shell 实例与 I/O
 * ================================================================ */

Shell shell;
static char shellBuffer[256];
static mk_chardev_t *shell_uart;

/**
 * @brief 用户 shell 写回调
 */
static signed short userShellWrite(char *data, unsigned short len)
{
    unsigned short i;

    for (i = 0; i < len; i++)
    {
        mk_console_putc((int)(unsigned char)data[i]);
    }

    return (signed short)len;
}

/**
 * @brief 用户 shell 读回调 - 阻塞读取一个字符
 *
 * 依赖 mk_chardev_open 已设置阻塞模式，mk_chardev_read 在无数据时自动挂起线程。
 */
static signed short userShellRead(char *data, unsigned short len)
{
    int ret;

    (void)len;

    ret = mk_chardev_read(shell_uart, (uint8_t *)data, 1, 0);
    if (ret <= 0)
    {
        return 0;
    }

    return (signed short)ret;
}

/* ================================================================
 *  VFS 文件系统回调
 * ================================================================ */

#define CWD_MAX 64
static char cwd[CWD_MAX] = "/";

/**
 * @brief 路径规范化 - 解析 "." 和 ".."
 *
 * @param dst  输出缓冲区
 * @param src  输入路径
 * @param size 输出缓冲区大小
 * @return 0 成功，-1 失败
 */
static int shell_normalize_path(char *dst, const char *src, size_t size)
{
    char temp[CWD_MAX];
    char *p = temp;
    size_t cap = sizeof(temp);

    if (!src || !dst || size == 0)
        return -1;

    /* 绝对路径或相对路径 */
    if (src[0] == '/')
    {
        *p++ = '/';
        cap--;
        src++;
    }
    else
    {
        /* 相对路径：从 cwd 开始 */
        size_t cwd_len = strlen(cwd);
        if (cwd_len >= cap)
            return -1;
        memcpy(p, cwd, cwd_len);
        p += cwd_len;
        cap -= cwd_len;
    }

    /* 逐分量处理：手动分割 '/' */
    {
        const char *s = src;
        const char *tok_start;
        size_t tok_len;
        size_t remain;

        while (*s)
        {
            while (*s == '/')
                s++;
            if (*s == '\0')
                break;

            tok_start = s;
            while (*s && *s != '/')
                s++;
            tok_len = (size_t)(s - tok_start);

            if (tok_len == 1 && tok_start[0] == '.')
            {
                /* 忽略 "." */
            }
            else if (tok_len == 2 && tok_start[0] == '.' && tok_start[1] == '.')
            {
                /* 回退一级 */
                if (p > temp + 1)
                {
                    p--;
                    while (p > temp && *p != '/')
                        p--;
                    if (p == temp)
                        p++;
                }
            }
            else
            {
                remain = (size_t)(temp + sizeof(temp) - p);
                if (remain < tok_len + 2)
                    return -1;
                if (p > temp && *(p - 1) != '/')
                    *p++ = '/';
                memcpy(p, tok_start, tok_len);
                p += tok_len;
            }
        }
    }

    if (p == temp)
        *p++ = '/';
    *p = '\0';

    {
        size_t len = (size_t)(p - temp);
        if (len >= size)
            return -1;
        memcpy(dst, temp, len + 1);
    }

    return 0;
}

/**
 * @brief 切换工作目录
 */
static size_t shell_chdir(char *path)
{
    struct stat st;
    char resolved[CWD_MAX];

    if (shell_normalize_path(resolved, path, sizeof(resolved)) != 0)
        return 0;

    /* 验证目标路径存在且是目录 */
    if (mk_vfs_stat(resolved, &st) != 0)
        return 0;

    if (!(st.st_mode & S_IFDIR))
        return 0;

    strncpy(cwd, resolved, sizeof(cwd) - 1);
    cwd[sizeof(cwd) - 1] = '\0';

    return strlen(cwd);
}

/**
 * @brief 列出目录内容
 */
static size_t shell_listdir(char *dir, char *buffer, size_t maxLen)
{
    int fd;
    mk_vfs_dirent_t dirent;
    size_t pos = 0;
    size_t len;

    fd = mk_vfs_open(dir, O_RDONLY | O_DIRECTORY);
    if (fd < 0)
        return 0;

    while (mk_vfs_readdir(fd, &dirent) == 0)
    {
        len = strlen(dirent.name);
        if (pos + len + 2 < maxLen)
        {
            memcpy(buffer + pos, dirent.name, len);
            pos += len;
            buffer[pos++] = '\t';
        }
    }

    mk_vfs_close(fd);

    if (pos > 0)
        pos--; /* 去掉末尾的 tab */
    buffer[pos] = '\0';

    return pos;
}

/* ================================================================
 *  shell 线程入口
 * ================================================================ */

void shell_thread(void *arg)
{
    (void)arg;

    /* 查找 UART 设备并设置为阻塞模式 */
    shell_uart = mk_chardev_find(CONFIG_CONSOLE_DEV);
    if (!shell_uart)
        return;

    {
        int ret = mk_chardev_open(shell_uart, 0);
        if (ret < 0)
        {
            mk_chardev_put(shell_uart);
            shell_uart = NULL;
            return;
        }
    }

    shell.write = userShellWrite;
    shell.read = userShellRead;

    shellInit(&shell, shellBuffer, sizeof(shellBuffer));

    /* 进入 shell 主循环，永不返回 */
    shellTask(&shell);
}

/* ================================================================
 *  命令实现
 * ================================================================ */

/**
 * @brief cd - 切换工作目录
 *
 * 用法: cd <dir>
 */
static int cmd_cd(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    if (argc < 2)
    {
        /* 无参数：回到根目录 */
        strncpy(cwd, "/", sizeof(cwd) - 1);
        cwd[sizeof(cwd) - 1] = '\0';
        shellSetPath(s, cwd);
        return 0;
    }

    if (shell_chdir(argv[1]) == 0)
    {
        shellWriteString(s, "cd: no such directory\r\n");
        return -1;
    }

    /* 同步 shell 显示的路径 */
    shellSetPath(s, cwd);

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 cd, cmd_cd, change directory(cd[dir]));

/**
 * @brief ls - 列出目录内容
 *
 * 用法: ls [dir]
 */
#define LS_BUF_SIZE 512
static int cmd_ls(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    const char *dir;
    char *buf;
    char resolved[CWD_MAX];

    dir = (argc >= 2) ? argv[1] : cwd;

    /* 解析相对路径 */
    if (shell_normalize_path(resolved, dir, sizeof(resolved)) != 0)
    {
        shellWriteString(s, "ls: invalid path\r\n");
        return -1;
    }

    buf = (char *)mk_kmem_alloc(LS_BUF_SIZE);
    if (!buf)
    {
        shellWriteString(s, "ls: no memory\r\n");
        return -1;
    }

    if (shell_listdir(resolved, buf, LS_BUF_SIZE) > 0)
    {
        shellWriteString(s, buf);
    }
    shellWriteString(s, "\r\n");

    mk_kmem_free(buf);

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 ls, cmd_ls, list directory(ls[dir]));

/**
 * @brief mkrtos - 显示 MKRTOS 系统信息
 */
static int cmd_mkrtos(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    (void)argc;
    (void)argv;

    shellWriteString(s, "MKRTOS Lite\r\n");
    shellWriteString(s, "Arch:   " CONFIG_ARCH "\r\n");
    shellWriteString(s, "Board:  " CONFIG_BOARD_NAME "\r\n");

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 mkrtos, cmd_mkrtos, show MKRTOS system info);

/**
 * @brief pwd - 显示当前工作目录
 */
static int cmd_pwd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    shellWriteString(shellGetCurrent(), cwd);
    shellWriteString(shellGetCurrent(), "\r\n");

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 pwd, cmd_pwd, print working directory);

/**
 * @brief 将用户输入的路径解析为 VFS 可用的绝对路径
 */
static const char *shell_resolve(char *resolved, const char *path)
{
    if (shell_normalize_path(resolved, path, CWD_MAX) != 0)
        return NULL;
    return resolved;
}

/**
 * @brief cat - 显示文件内容
 */
static int cmd_cat(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char path[CWD_MAX];
    int fd;
    uint8_t buf[128];
    ssize_t n;

    if (argc < 2 || !shell_resolve(path, argv[1]))
    {
        shellWriteString(s, "usage: cat <file>\r\n");
        return -1;
    }

    fd = mk_vfs_open(path, O_RDONLY);
    if (fd < 0)
    {
        shellWriteString(s, "cat: open failed\r\n");
        return -1;
    }

    while ((n = mk_vfs_read(fd, buf, sizeof(buf))) > 0)
    {
        s->write((char *)buf, (unsigned short)n);
    }
    shellWriteString(s, "\r\n");
    mk_vfs_close(fd);

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 cat, cmd_cat, print file content(cat<file>));

/**
 * @brief cp - 复制文件
 */
static int cmd_cp(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char src[CWD_MAX], dst[CWD_MAX];
    int fd_src, fd_dst;
    uint8_t buf[128];
    ssize_t n;

    if (argc < 3 || !shell_resolve(src, argv[1]) || !shell_resolve(dst, argv[2]))
    {
        shellWriteString(s, "usage: cp <src> <dst>\r\n");
        return -1;
    }

    fd_src = mk_vfs_open(src, O_RDONLY);
    if (fd_src < 0)
    {
        shellWriteString(s, "cp: open src failed\r\n");
        return -1;
    }

    fd_dst = mk_vfs_open(dst, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd_dst < 0)
    {
        shellWriteString(s, "cp: open dst failed\r\n");
        mk_vfs_close(fd_src);
        return -1;
    }

    while ((n = mk_vfs_read(fd_src, buf, sizeof(buf))) > 0)
    {
        if (mk_vfs_write(fd_dst, buf, (size_t)n) < 0)
        {
            shellWriteString(s, "cp: write error\r\n");
            mk_vfs_close(fd_src);
            mk_vfs_close(fd_dst);
            return -1;
        }
    }

    mk_vfs_close(fd_src);
    mk_vfs_close(fd_dst);

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 cp, cmd_cp, copy file(cp<src><dst>));

/**
 * @brief mv - 移动/重命名文件
 */
static int cmd_mv(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char old[CWD_MAX], new[CWD_MAX];

    if (argc < 3 || !shell_resolve(old, argv[1]) || !shell_resolve(new, argv[2]))
    {
        shellWriteString(s, "usage: mv <old> <new>\r\n");
        return -1;
    }

    if (mk_vfs_rename(old, new) != 0)
    {
        shellWriteString(s, "mv: rename failed\r\n");
        return -1;
    }

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 mv, cmd_mv, move / rename file(mv<old><new>));

/**
 * @brief mkdir - 创建目录
 */
static int cmd_mkdir(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char path[CWD_MAX];

    if (argc < 2 || !shell_resolve(path, argv[1]))
    {
        shellWriteString(s, "usage: mkdir <dir>\r\n");
        return -1;
    }

    if (mk_vfs_mkdir(path) != 0)
    {
        shellWriteString(s, "mkdir: failed\r\n");
        return -1;
    }

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 mkdir, cmd_mkdir, create directory(mkdir<dir>));

/**
 * @brief rm - 删除文件
 */
static int cmd_rm(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char path[CWD_MAX];

    if (argc < 2 || !shell_resolve(path, argv[1]))
    {
        shellWriteString(s, "usage: rm <file>\r\n");
        return -1;
    }

    if (mk_vfs_unlink(path) != 0)
    {
        shellWriteString(s, "rm: failed\r\n");
        return -1;
    }

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 rm, cmd_rm, remove file(rm<file>));

/**
 * @brief rmdir - 删除目录
 */
static int cmd_rmdir(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char path[CWD_MAX];

    if (argc < 2 || !shell_resolve(path, argv[1]))
    {
        shellWriteString(s, "usage: rmdir <dir>\r\n");
        return -1;
    }

    if (mk_vfs_rmdir(path) != 0)
    {
        shellWriteString(s, "rmdir: failed\r\n");
        return -1;
    }

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 rmdir, cmd_rmdir, remove directory(rmdir<dir>));

/**
 * @brief echo - 输出文本
 */
static int cmd_echo(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    for (int i = 1; i < argc; i++)
    {
        shellWriteString(s, argv[i]);
        if (i < argc - 1)
            shellWriteString(s, " ");
    }
    shellWriteString(s, "\r\n");

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 echo, cmd_echo, print text(echo[text...]));

#if IS_ENABLED(CONFIG_KNL_TEST)
/**
 * @brief test - 运行内核测试
 */
static int cmd_test(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    (void)argc;
    (void)argv;

    shellWriteString(s, "running kernel tests...\r\n");
    run_all_tests();
    shellWriteString(s, "tests done.\r\n");

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 test, cmd_test, run kernel test suite);
#endif

/**
 * @brief free - 打印内核堆内存布局
 */
static int cmd_free(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    mk_kmem_trace();
    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 free, cmd_free, show kernel heap memory layout);

#if IS_ENABLED(CONFIG_RTC)
/**
 * @brief 简单字符串转整数 (无依赖，用于 date 解析)
 */
static int atoi_n(const char *s, int len)
{
    int v = 0;
    for (int i = 0; i < len && s[i] >= '0' && s[i] <= '9'; i++)
        v = v * 10 + (s[i] - '0');
    return v;
}

/**
 * @brief date - 显示或设置 RTC 日期时间
 *
 * 用法:
 *   date                            显示当前时间
 *   date [-s|set] YYYY-MM-DD HH:MM:SS  设置时间
 */
static int cmd_date(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    mk_rtc_time_t rt;
    char buf[32];

    if (argc >= 2 && (strcmp(argv[1], "set") == 0 ||
                      strcmp(argv[1], "-s") == 0))
    {
        int year, mon, day, hour, min, sec;

        if (argc < 4)
        {
            shellWriteString(s, "Usage: date [-s] YYYY-MM-DD HH:MM:SS\r\n");
            return -1;
        }

        /* 解析 YYYY-MM-DD */
        const char *d = argv[2];
        if (strlen(d) != 10 || d[4] != '-' || d[7] != '-')
            goto fmt_err;
        year = atoi_n(d, 4);
        mon  = atoi_n(d + 5, 2);
        day  = atoi_n(d + 8, 2);

        /* 解析 HH:MM:SS */
        const char *t_str = argv[3];
        if (strlen(t_str) != 8 || t_str[2] != ':' || t_str[5] != ':')
            goto fmt_err;
        hour = atoi_n(t_str, 2);
        min  = atoi_n(t_str + 3, 2);
        sec  = atoi_n(t_str + 6, 2);

        if (year < 2000 || year > 2099 || mon < 1 || mon > 12 ||
            day < 1 || day > 31 || hour > 23 || min > 59 || sec > 59)
        {
            shellWriteString(s, "date: value out of range\r\n");
            return -1;
        }

        rt.tm_year = (uint8_t)(year - 1900);
        rt.tm_mon  = (uint8_t)mon;
        rt.tm_mday = (uint8_t)day;
        rt.tm_hour = (uint8_t)hour;
        rt.tm_min  = (uint8_t)min;
        rt.tm_sec  = (uint8_t)sec;
        rt.tm_wday = 0;

        if (rtc_write_time(&rt) != 0)
        {
            shellWriteString(s, "date: RTC write failed\r\n");
            return -1;
        }

        shellWriteString(s, "date: time set\r\n");
        return 0;

    fmt_err:
        shellWriteString(s, "date: invalid format, use YYYY-MM-DD HH:MM:SS\r\n");
        return -1;
    }

    /* 显示当前时间 */
    if (rtc_read_time(&rt) != 0)
    {
        shellWriteString(s, "date: RTC read failed\r\n");
        return -1;
    }

    xsnprintf(buf, sizeof(buf),
              "%04d-%02d-%02d %02d:%02d:%02d\r\n",
              rt.tm_year + 1900, rt.tm_mon, rt.tm_mday,
              rt.tm_hour, rt.tm_min, rt.tm_sec);
    shellWriteString(s, buf);
    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 date, cmd_date, show/set RTC date and time);
#endif

/**
 * @brief blkdev - 查看块设备与分区表信息
 *
 * 不带参数：列出所有 /dev 下的块设备及几何信息
 */
struct blkdev_shell_ctx
{
    Shell *s;
    char *line;
    int line_size;
    int count;
};

static int blkdev_shell_cb(mk_blkdev_t *dev, void *arg)
{
    struct blkdev_shell_ctx *c = (struct blkdev_shell_ctx *)arg;
    xsnprintf(c->line, c->line_size,
              "  /dev/%-16s blocks=%-4d bsize=%-5d\r\n",
              dev->name, (int)dev->block_count, (int)dev->block_size);
    shellWriteString(c->s, c->line);
    if (dev->is_partition)
    {
        xsnprintf(c->line, c->line_size, "  (partition)");
        shellWriteString(c->s, c->line);
    }
    shellWriteString(c->s, "");
    c->count++;
    return 0;
}
/*
 * blkdev pt：打印 boot_info 中的分区表
 */
static int cmd_blkdev(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    char line[128];
    mk_blkdev_t *dev;
    int count = 0;
#if IS_ENABLED(CONFIG_BLKDEV)
    mk_boot_info_t *info = mk_arch_get_boot_info();
#endif

    /* 分区表模式 */
    if (argc >= 2 && strcmp(argv[1], "pt") == 0)
    {
#if IS_ENABLED(CONFIG_BLKDEV)
        flash_part_table_t *pt;
        if (!info)
        {
            shellWriteString(s, "no boot info\r\n");
            return 0;
        }
        pt = &info->part_table;
        xsnprintf(line, sizeof(line), "Partition Table: %d device(s), %d partition(s)\r\n",
                  pt->dev_num, pt->part_num);
        shellWriteString(s, line);

        for (int i = 0; i < pt->dev_num; i++)
        {
            xsnprintf(line, sizeof(line),
                      "  dev[%d]: %s  block=%d count=%d rw=(%d,%d)\r\n",
                      i, pt->devs[i].name,
                      (int)pt->devs[i].block_size, (int)pt->devs[i].block_count,
                      (int)pt->devs[i].read_size, (int)pt->devs[i].write_size);
            shellWriteString(s, line);
        }
        for (int i = 0; i < pt->part_num; i++)
        {
            xsnprintf(line, sizeof(line),
                      "  part[%d]: %s  dev=%d start=%d count=%d\r\n",
                      i, pt->entries[i].name ? pt->entries[i].name : "?",
                      (int)pt->entries[i].dev_idx,
                      (int)pt->entries[i].start_block, (int)pt->entries[i].block_count);
            shellWriteString(s, line);
        }
        if (pt->dev_num == 0)
            shellWriteString(s, "  (empty)\r\n");
#else
        shellWriteString(s, "BLKDEV not enabled\r\n");
#endif
        return 0;
    }

    shellWriteString(s, "Block Devices:\r\n");
    {
        struct blkdev_shell_ctx ctx;
        ctx.s = s;
        ctx.line = line;
        ctx.line_size = sizeof(line);
        ctx.count = 0;
        mk_blkdev_foreach(blkdev_shell_cb, &ctx);
        count = ctx.count;
    }
    if (count == 0)
        shellWriteString(s, "  (none)\r\n");

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 blkdev, cmd_blkdev, show block devices &partitions(blkdev[pt]));

#if IS_ENABLED(CONFIG_SHELL_MKFS)
/**
 * @brief mkfs - 格式化块设备
 *
 * 用法: mkfs -t <fstype> <device> [options]
 *   -t <fstype>  文件系统类型（通过 mk_vfs_fs_ops_t.format 回调分发）
 *   <device>     块设备路径（如 /dev/ram0 或 ram0）
 *   其余参数由各文件系统的 format 回调自行解析
 */
static int cmd_mkfs(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    const char *fstype = NULL;
    const char *devpath = NULL;
    mk_vfs_type_t *fs_type;
    int ret, i, fmt_argc;
    char **fmt_argv;

    for (i = 1; i < argc;)
    {
        if (strcmp(argv[i], "-t") == 0 && i + 1 < argc)
        {
            fstype = argv[i + 1];
            i += 2;
        }
        else
        {
            devpath = argv[i];
            i++;
            break;
        }
    }

    if (!fstype || !devpath)
    {
        shellWriteString(s, "usage: mkfs -t <fstype> <device> [options]\r\n");
        return -1;
    }

    if (strncmp(devpath, "/dev/", 5) == 0)
        devpath += 5;

    fs_type = mk_vfs_find_fs_type(fstype);
    if (!fs_type || !fs_type->ops || !fs_type->ops->format)
    {
        shellWriteString(s, "mkfs: unsupported or unknown filesystem type\r\n");
        return -1;
    }

    fmt_argc = argc - i;
    fmt_argv = argv + i;

    ret = fs_type->ops->format(NULL, devpath, fmt_argc, fmt_argv);

    if (ret == 0)
        shellWriteString(s, "mkfs: format complete\r\n");
    else
        shellWriteString(s, "mkfs: format failed\r\n");

    return ret;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 mkfs, cmd_mkfs, format a block device(mkfs - t<fstype><device>[options]));
#endif /* CONFIG_SHELL_MKFS */
#include <app.h>
/**
 * @brief test - 运行内核测试
 */
static int cmd_exec(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    (void)argc;
    (void)argv;
    if (argc < 2) {
        shellWriteString(s, "usage: exec <app_name>\r\n");
        return -1;
    }
    return mk_app_lunch(argv[1], argc - 1, argv + 1);
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 exec, cmd_exec, run app.);

#if IS_ENABLED(CONFIG_YMODEM)
#include <uart.h>

/**
 * @brief shell 写回调 — 直接输出到 UART（无时间戳）
 *
 * ymodem 协议传输期间用于替换 shell->write，
 * 使用 mk_console_write_raw 直接输出原始字节。
 */
static signed short ymodemShellWrite(char *data, unsigned short len)
{
    mk_console_write_raw((const uint8_t *)data, (size_t)len);
    return (signed short)len;
}

/**
 * @brief ymodem - Ymodem 文件传输协议
 *
 * 用法: ymodem rx <filepath>  接收文件（从串口保存到本地）
 *       ymodem tx <filepath>  发送文件（从本地通过串口发送）
 *
 * 传输期间 console 被挂起，串口由 ymodem 协议独占。
 */
static int cmd_ymodem(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    int ret;
    signed short (*orig_write)(char *, unsigned short);

    if (argc < 3)
    {
        shellWriteString(s, "usage: ymodem rx|tx <filepath>\r\n");
        return -1;
    }

    /* 保存原始 shell 写回调，挂起 console */
    orig_write = s->write;
    mk_console_suspend();

    /* 替换为原始输出回调（绕过 console 时间戳和挂起检查） */
    s->write = ymodemShellWrite;

    /* 设置接收文件的存放路径为当前工作目录 */
    mk_ymodem_set_rx_path(cwd);

    if (strcmp(argv[1], "rx") == 0)
    {
        /* 清空 UART 接收缓冲 */
        mk_chardev_ioctl(shell_uart, MK_UART_IOC_FLUSH_RX, NULL);

        ret = mk_ymodem_run_rx(shell_uart);

        /* 恢复 console 输出提示信息 */
        mk_console_resume();
        s->write = orig_write;

        if (ret == YMODEM_OK)
        {
            shellWriteString(s, "\r\nYmodem receive: SUCCESS\r\n");
        }
        else
        {
            shellWriteString(s, "\r\nYmodem receive: FAILED\r\n");
        }
    }
    else if (strcmp(argv[1], "tx") == 0)
    {
        /* 设置要发送的文件 */
        if (mk_ymodem_tx_set_file(argv[2]) != YMODEM_OK)
        {
            s->write = orig_write;
            mk_console_resume();
            shellWriteString(s, "ymodem: failed to set tx file\r\n");
            return -1;
        }

        /* 清空 UART 接收缓冲 */
        mk_chardev_ioctl(shell_uart, MK_UART_IOC_FLUSH_RX, NULL);

        ret = mk_ymodem_run_tx(shell_uart);

        /* 恢复 console 输出提示信息 */
        mk_console_resume();
        s->write = orig_write;

        if (ret == YMODEM_OK)
        {
            shellWriteString(s, "\r\nYmodem send: SUCCESS\r\n");
        }
        else
        {
            shellWriteString(s, "\r\nYmodem send: FAILED\r\n");
        }
    }
    else
    {
        s->write = orig_write;
        mk_console_resume();
        shellWriteString(s, "usage: ymodem rx|tx <filepath>\r\n");
        return -1;
    }

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 ymodem, cmd_ymodem, ymodem file transfer(ymodem rx|tx <file>));
#endif /* CONFIG_YMODEM */

static int cmd_panic(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    *(int *)(-1) = 0;  // 故意造空指针异常
    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 panic, cmd_panic, panic kennel);

/* ================================================================
 * sync 命令 — 列出所有命名同步对象
 * ================================================================ */

static bool_t cmd_sync_foreach_cb(const char *name, enum mk_knl_obj_type type,
                                  mk_kobject_t *kobj, int ref_count, void *arg)
{
    Shell *s = (Shell *)arg;
    const char *type_str;

    (void)kobj;

    switch (type) {
    case MK_MUTEX_KOBJ_TYPE:        type_str = "mutex      "; break;
    case MK_SEMAPHORE_KOBJ_TYPE:    type_str = "semaphore  "; break;
    case MK_MESSAGE_QUEUE_KOBJ_TYPE:type_str = "mq         "; break;
    default:                     type_str = "unknown    "; break;
    }

    shellPrint(s, "%-12s %-20s %d\r\n", type_str, name, ref_count);
    return TRUE;
}

static int cmd_sync(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    (void)argc;
    (void)argv;

    if (mk_sync_name_is_empty())
    {
        shellWriteString(s, "No named sync objects.\r\n");
        return 0;
    }

    shellWriteString(s, "Type         Name                 RefCount\r\n");
    shellWriteString(s, "--------     ----------------     --------\r\n");
    mk_sync_name_foreach(cmd_sync_foreach_cb, s);

    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 sync, cmd_sync,
                 list named sync objects (mutex/sem/mq));

/* ================================================================
 *  kill 命令 — 按 PID 终止进程
 * ================================================================ */

static int cmd_kill(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    if (argc < 2)
    {
        shellWriteString(s, "usage: kill <pid>\r\n");
        return -1;
    }

    /* 解析 PID */
    int pid = 0;
    {
        const char *p = argv[1];

        while (*p >= '0' && *p <= '9')
        {
            pid = pid * 10 + (*p - '0');
            p++;
        }
        if (*p != '\0' || p == argv[1])
        {
            shellPrint(s, "kill: invalid pid '%s'\r\n", argv[1]);
            return -1;
        }
    }

    mk_task_t *task = mk_task_find_by_pid(pid);
    if (!task)
    {
        shellPrint(s, "kill: task %d not found\r\n", pid);
        return -1;
    }

    const char *name = mk_task_get_name(task);
    shellPrint(s, "kill: terminating task %d (%s)\r\n",
               pid, name ? name : "?");

    /*
     * mk_task_kill 可能自杀（若 shell 在 target task 中），
     * 因此调用前释放 find_by_pid 取的引用。
     */
    mk_kobject_release_dec_and_check(&task->kobj);
    mk_task_kill(task);

    /*
     * 正常情况下 mk_task_kill 不会返回（若 shell 自身属于 target task）。
     * 若 shell 不在 target task 中，返回到命令循环。
     */
    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 kill, cmd_kill, terminate a task by PID(kill <pid>));

#if IS_ENABLED(CONFIG_THREAD_STAT)

/* ================================================================
 *  ps / top 命令 — 线程 CPU 占用率统计
 * ================================================================ */

/**
 * @brief 将线程状态枚举转为可读字符串
 */
static const char *thread_state_str(enum mk_thread_state status)
{
    enum mk_thread_state base = status & ~(MK_THREAD_WAKEUP_SIGNAL |
                                        MK_THREAD_WAKEUP_FORCE);
    switch (base) {
    case MK_THREAD_IDLE:    return "IDLE";
    case MK_THREAD_SUSPEND: return "SUSP";
    case MK_THREAD_READY:   return "READY";
    case MK_THREAD_DYING:   return "DYING";
    case MK_THREAD_DEAD:    return "DEAD";
    default:             return "????";
    }
}

/**
 * @brief 格式化一行线程信息（ps/top 共用）
 */
static void thread_print_line(Shell *s, mk_thread_t *th, uint32_t cpu_pct)
{
    const char *name = mk_kobject_get_name(&th->kobj);
    size_t stack_used = mk_thread_stack_max_usage(th);
    int pid = th->tk ? (int)th->tk->pid : -1;
    char line[104];

    xsnprintf(line, sizeof(line),
              "%-4d %-4d %-4d %-6s %-3lu%%  %-4lu/%-4lu %s\r\n",
              th->tid,
              pid,
              mk_thread_get_prio(th),
              thread_state_str(th->status),
              (unsigned long)cpu_pct,
              (unsigned long)stack_used,
              (unsigned long)th->k_stack_size,
              (name && name[0]) ? name : "-");
    shellWriteString(s, line);
}

/**
 * @brief ps — 显示所有线程（CPU% 为启动以来占比）
 */
static bool_t cmd_ps_cb(mk_thread_t *th, void *arg)
{
    Shell *s = (Shell *)arg;
    uint64_t now_ns = mk_time_now_ns();
    uint32_t cpu_pct = (now_ns > 0)
        ? (uint32_t)(th->runtime_ns * 100 / now_ns) : 0;

    if (th->tid < 0)
        return TRUE;

    thread_print_line(s, th, cpu_pct);
    return TRUE;
}

static int cmd_ps(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    (void)argc;
    (void)argv;

    shellWriteString(s, "TID  PID  PRI  STATUS  CPU%  STACK(used/total)  NAME\r\n");
    shellWriteString(s, "---- ---- ---- ------  ----  -----------------  ----\r\n");
    mk_thread_foreach(cmd_ps_cb, s);
    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 ps, cmd_ps,
                 show thread list with CPU/stack usage(ps));

/* ---- top 命令 ---- */

#define TOP_MAX_THREADS 128

struct top_entry {
    mk_thread_t *th;
    uint64_t  snap_ns;   /* pass 0: 快照值 */
    uint64_t  delta_ns;  /* pass 1: 计算出的 delta */
};

struct top_ctx {
    Shell *s;
    int pass;              /* 0=快照, 1=计算 delta */
    int count;
    uint64_t total_delta;  /* pass 1 累加，用于归一化 */
    struct top_entry entries[TOP_MAX_THREADS];
};

static bool_t top_cb(mk_thread_t *th, void *arg)
{
    struct top_ctx *ctx = (struct top_ctx *)arg;

    if (th->tid < 0)
        return TRUE;

    if (ctx->pass == 0)
    {
        /* 第一遍：收集快照 */
        if (ctx->count >= TOP_MAX_THREADS)
            return FALSE;
        ctx->entries[ctx->count].th = th;
        ctx->entries[ctx->count].snap_ns = th->runtime_ns;
        ctx->entries[ctx->count].delta_ns = 0;
        ctx->count++;
    }
    else
    {
        /* 第二遍：计算 delta，累加到 total_delta */
        for (int i = 0; i < ctx->count; i++)
        {
            if (ctx->entries[i].th == th)
            {
                ctx->entries[i].delta_ns = th->runtime_ns - ctx->entries[i].snap_ns;
                ctx->total_delta += ctx->entries[i].delta_ns;
                break;
            }
        }
    }
    return TRUE;
}

/**
 * @brief top — 每秒刷新线程 delta CPU 占用率（归一化，总和=100%），按 q 退出
 */
#define TOP_INTERVAL_TICKS (CONFIG_SYS_SCHE_HZ / 10) /* 100ms per chunk */
#define TOP_CHUNKS 10                                /* 10 chunks = 1s */

static int cmd_top(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    (void)argc;
    (void)argv;

    shellWriteString(s, "top: press 'q' to quit\r\n");

    for (;;)
    {
        struct top_ctx *ctx = mk_kmem_alloc(sizeof(struct top_ctx));
        if (!ctx)
        {
            shellWriteString(s, "top: no memory\r\n");
            return -1;
        }

        ctx->s = s;
        ctx->pass = 0;
        ctx->count = 0;
        ctx->total_delta = 0;

        /* 第一遍：快照所有线程的 runtime_ns */
        mk_thread_foreach(top_cb, ctx);

        /* 睡眠约 1 秒，每 100ms 检查一次是否有 'q' 输入 */
        int quit = 0;
        for (int i = 0; i < TOP_CHUNKS; i++)
        {
            mk_schedule_timeout(TOP_INTERVAL_TICKS);

            if (mk_chardev_poll(shell_uart, POLLIN) & POLLIN)
            {
                uint8_t ch;
                while (mk_chardev_read(shell_uart, &ch, 1, O_NONBLOCK) > 0)
                {
                    if (ch == 'q' || ch == 'Q')
                        quit = 1;
                }
                if (quit)
                    break;
            }
        }

        /* 第二遍：计算每个线程的 delta，累加 total_delta */
        ctx->pass = 1;
        mk_thread_foreach(top_cb, ctx);

        /* 基于总 delta 显示，舍入修正保证总和 = 100% */
        {
            uint32_t pcts[TOP_MAX_THREADS];
            uint32_t sum_pct = 0;
            int last_valid = -1;

            /* 预计算所有百分比，使用四舍五入减少截断误差 */
            for (int i = 0; i < ctx->count; i++)
            {
                uint32_t pct = (ctx->total_delta > 0)
                    ? (uint32_t)((ctx->entries[i].delta_ns * 100
                                  + ctx->total_delta / 2) / ctx->total_delta)
                    : 0;
                pcts[i] = pct;
                sum_pct += pct;
                if (ctx->entries[i].delta_ns > 0)
                    last_valid = i;
            }

            /* 舍入误差修正：确保总和精确 = 100% */
            if (last_valid >= 0 && sum_pct != 100)
                pcts[last_valid] = (uint32_t)((int32_t)pcts[last_valid]
                                              + 100 - (int32_t)sum_pct);

            shellWriteString(s, "\r\nTID  PID  PRI  STATUS  CPU%  STACK(used/total)  NAME\r\n");
            shellWriteString(s, "---- ---- ---- ------  ----  -----------------  ----\r\n");
            for (int i = 0; i < ctx->count; i++)
                thread_print_line(s, ctx->entries[i].th, pcts[i]);
        }

        mk_kmem_free(ctx);

        if (quit)
            break;
    }
    return 0;
}
SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
                 top, cmd_top,
                 show delta CPU/stack usage(top, q to quit));

#endif /* CONFIG_THREAD_STAT */

/* ================================================================
 * uptime — 显示系统开机时间
 * ================================================================ */

/**
 * @brief uptime — 显示系统自启动以来的运行时间
 *
 * 输出三种格式:
 *   - 秒 + 微秒    : "123 s 456789 us"
 *   - 带小数秒      : "123.456789 s"
 *   - 总毫秒        : "123456 ms"
 */
static int cmd_uptime(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    (void)argc;
    (void)argv;

    uint64_t ns = mk_time_now_ns();
    uint64_t seconds = ns / 1000000000ULL;
    uint64_t us      = (ns % 1000000000ULL) / 1000ULL;
    uint64_t ms      = ns / 1000000ULL;

    char buf[128];
    xsnprintf(buf, sizeof(buf),
              "uptime: %lu s %lu us  |  %lu.%06lu s  |  %lu ms\r\n",
              (unsigned long)seconds,
              (unsigned long)us,
              (unsigned long)seconds,
              (unsigned long)us,
              (unsigned long)ms);
    shellWriteString(s, buf);

    return 0;
}

SHELL_EXPORT_CMD(
    SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    uptime, cmd_uptime,
    show system uptime (s+us | decimal s | ms));


static int cmd_reboot(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    (void)argc;
    (void)argv;

    shellWriteString(s, "Rebooting system...\r\n");
    // 调用系统重启函数
    mk_sys_reset();
    return 0;
}

SHELL_EXPORT_CMD(
    SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    reboot, cmd_reboot,
    reboot the system);
