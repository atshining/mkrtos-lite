/**
 * @file klog_cmd.c
 * @brief 内核日志维护命令 — shell 接口
 *
 * 命令:
 *   klog show [N]     - 显示最近 N 行日志 (默认 20)
 *   klog dump         - 导出全部日志（回调方式，无长度限制）
 *   klog clear        - 清空所有日志文件和缓冲区
 *   klog level [0-5]  - 查看或设置日志级别
 *   klog stat         - 显示统计信息
 */

#include <util.h>
#if IS_ENABLED(CONFIG_KLOG)

#include "shell.h"
#include <klog.h>
#include <string.h>
#include <kmem.h>

#define KLOG_SHOW_BUF_SIZE  4096

/**
 * @brief klog_dump 的回调 — 将数据块输出到 shell
 */
static void klog_dump_cb(const char *data, void *user)
{
    Shell *s = (Shell *)user;
    shellWriteString(s, data);
}

/**
 * @brief klog — 内核日志管理
 *
 * 用法:
 *   klog show [N]    显示最近 N 行日志 (默认 20)
 *   klog dump         导出全部日志（无行数限制）
 *   klog clear        清空所有日志文件
 *   klog level [0-5]  查看或设置日志级别
 *                     0=NONE 1=ERROR 2=WARNING 3=INFO 4=DEBUG 5=VERBOSE
 *   klog stat         显示统计信息
 */
static int cmd_klog(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    if (argc < 2)
    {
        shellWriteString(s,
            "usage: klog show|dump|clear|level|stat\r\n"
            "  show [N]     show last N log lines (default 20)\r\n"
            "  dump         dump all logs (no line limit)\r\n"
            "  clear        clear all log files\r\n"
            "  level [0-5]  get/set log level (0=NONE..5=VERBOSE)\r\n"
            "  stat         show log statistics\r\n");
        return -1;
    }

    if (strcmp(argv[1], "show") == 0)
    {
        int lines = 20;

        if (argc >= 3)
        {
            lines = atoi(argv[2]);
            if (lines <= 0 || lines > 500)
                lines = 20;
        }

        char *buf = (char *)mk_kmem_alloc(KLOG_SHOW_BUF_SIZE);
        if (!buf)
        {
            shellWriteString(s, "klog: no memory\r\n");
            return -1;
        }

        int len = mk_klog_read_logs(buf, KLOG_SHOW_BUF_SIZE, lines);
        if (len > 0)
        {
            shellWriteString(s, buf);
        }
        else
        {
            shellWriteString(s, "(no logs)\r\n");
        }
        mk_kmem_free(buf);
    }
    else if (strcmp(argv[1], "dump") == 0)
    {
        int total = mk_klog_dump_all(klog_dump_cb, s);
        if (total == 0)
            shellWriteString(s, "(no logs)\r\n");
    }
    else if (strcmp(argv[1], "clear") == 0)
    {
        if (mk_klog_clear() == 0)
            shellWriteString(s, "klog: all logs cleared\r\n");
        else
            shellWriteString(s, "klog: clear failed\r\n");
    }
    else if (strcmp(argv[1], "level") == 0)
    {
        if (argc >= 3)
        {
            int lv = atoi(argv[2]);
            if (lv < MK_KLOG_NONE || lv > MK_KLOG_VERBOSE)
            {
                shellWriteString(s, "klog: level must be 0-5\r\n");
                return -1;
            }
            mk_klog_set_level(lv);
        }

        char buf[48];
        xsnprintf(buf, sizeof(buf), "klog level: %d (%s)\r\n",
                  mk_klog_get_level(), klog_level_str(mk_klog_get_level()));
        shellWriteString(s, buf);
    }
    else if (strcmp(argv[1], "stat") == 0)
    {
        char buf[256];
        mk_klog_get_stats(buf, sizeof(buf));
        shellWriteString(s, buf);
    }
    else
    {
        shellWriteString(s, "klog: unknown subcommand, try: show|dump|clear|level|stat\r\n");
        return -1;
    }

    return 0;
}

SHELL_EXPORT_CMD(
    SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    klog, cmd_klog,
    kernel log manager(klog show|dump|clear|level|stat));

#endif /* CONFIG_KLOG */
