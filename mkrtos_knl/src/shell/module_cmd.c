/**
 * @file module_cmd.c
 * @brief 内核模块管理命令 — shell 接口
 *
 * 命令:
 *   insmod <name>  — 加载模块 (对标 Linux insmod)
 *   rmmod <name>   — 卸载模块 (对标 Linux rmmod)
 *   lsmod          — 列出所有已加载模块 (对标 Linux lsmod)
 */

#include <util.h>
#if IS_ENABLED(CONFIG_MODULE)

#include "shell.h"
#include <module.h>
#include <string.h>
#include <kmem.h>
#include <xprintf.h>

/* ================================================================
 * insmod — 加载模块 (对标 Linux insmod)
 * ================================================================ */

static int cmd_insmod(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    if (argc < 2)
    {
        shellWriteString(s, "usage: insmod <name>\r\n");
        return -1;
    }

    int ret = mk_module_load(argv[1]);
    if (ret < 0)
    {
        char buf[64];
        xsnprintf(buf, sizeof(buf), "insmod: %s failed (err %d)\r\n",
                  argv[1], ret);
        shellWriteString(s, buf);
        return -1;
    }

    char buf[64];
    xsnprintf(buf, sizeof(buf), "insmod: %s loaded\r\n", argv[1]);
    shellWriteString(s, buf);
    return 0;
}

/* ================================================================
 * rmmod — 卸载模块 (对标 Linux rmmod)
 * ================================================================ */

static int cmd_rmmod(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();

    if (argc < 2)
    {
        shellWriteString(s, "usage: rmmod <name>\r\n");
        return -1;
    }

    int ret = mk_module_unload(argv[1]);
    if (ret < 0)
    {
        char buf[64];
        xsnprintf(buf, sizeof(buf), "rmmod: %s failed (err %d)\r\n",
                  argv[1], ret);
        shellWriteString(s, buf);
        return -1;
    }

    char buf[64];
    xsnprintf(buf, sizeof(buf), "rmmod: %s unloaded\r\n", argv[1]);
    shellWriteString(s, buf);
    return 0;
}

/* ================================================================
 * lsmod — 列出已加载模块 (对标 Linux lsmod)
 * ================================================================ */

struct lsmod_ctx {
    Shell *s;
    int    count;
};

static void lsmod_cb(mk_module_t *mod, void *arg)
{
    struct lsmod_ctx *ctx = (struct lsmod_ctx *)arg;
    char buf[96];
    const char *state_str;

    switch (mod->state)
    {
    case MK_MOD_STATE_COMING:   state_str = "COMING";   break;
    case MK_MOD_STATE_LIVE:     state_str = "LIVE";     break;
    case MK_MOD_STATE_GOING:    state_str = "GOING";    break;
    default:                    state_str = "???";      break;
    }

    int ref = mk_ref_counter_val(&mod->ref);
    xsnprintf(buf, sizeof(buf),
              "%-20s %5u %5d %-6s 0x%08lx\r\n",
              mod->name,
              (unsigned)mod->ram_size,
              ref,
              state_str,
              (unsigned long)mod->text_base);
    shellWriteString(ctx->s, buf);
    ctx->count++;
}

static int cmd_lsmod(int argc, char *argv[])
{
    Shell *s = shellGetCurrent();
    struct lsmod_ctx ctx = { .s = s, .count = 0 };

    (void)argc;
    (void)argv;

    shellWriteString(s,
        "Module               Size   Ref  State  Text\r\n");
    shellWriteString(s,
        "-------------------- ----- ----- ------ --------\r\n");

    mk_module_foreach(lsmod_cb, &ctx);

    char buf[48];
    xsnprintf(buf, sizeof(buf), "\r\nTotal: %d module(s)\r\n", ctx.count);
    shellWriteString(s, buf);

    return 0;
}

/* ================================================================
 * 注册 shell 命令 (对标 Linux module-init-tools)
 * ================================================================ */

SHELL_EXPORT_CMD(
    SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    insmod, cmd_insmod,
    load kernel module: insmod <name>);

SHELL_EXPORT_CMD(
    SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    rmmod, cmd_rmmod,
    unload kernel module: rmmod <name>);

SHELL_EXPORT_CMD(
    SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    lsmod, cmd_lsmod,
    list loaded kernel modules);

#endif /* CONFIG_MODULE */
