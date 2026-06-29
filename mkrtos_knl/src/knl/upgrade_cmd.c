/**
 * @file upgrade_cmd.c
 * @brief upgrade shell 命令实现
 *
 * 命令:
 *   upgrade boot   <path>   升级 bootloader (A/B交替)
 *   upgrade kernel <path>   暂存内核升级 (需 reboot)
 *   upgrade app    <path>   安装 App 到 AppFS
 *   upgrade status         查看升级状态
 *   upgrade confirm        确认当前内核
 *   upgrade golden-update  强制刷新金内核
 *   upgrade version        查看版本号
 */

#include <util.h>
#if IS_ENABLED(CONFIG_UPGRADE) && IS_ENABLED(CONFIG_SHELL)

#include <upgrade.h>
#include <shell.h>
#include <string.h>
#include <printk.h>

static int cmd_upgrade(int argc, char *argv[])
{
    if (argc < 2) {
        mk_printk("Usage:\n");
        mk_printk("  upgrade boot   <path>   Upgrade bootloader (A/B alternating)\n");
        mk_printk("  upgrade kernel <path>   Stage kernel upgrade (needs reboot)\n");
        mk_printk("  upgrade app    <path>   Install app to AppFS\n");
        mk_printk("  upgrade status          Show upgrade status\n");
        mk_printk("  upgrade confirm         Confirm current kernel\n");
        mk_printk("  upgrade golden-update   Force refresh golden kernel\n");
        mk_printk("  upgrade version         Show version info\n");
        return -1;
    }

    if (strcmp(argv[1], "status") == 0) {
        mk_upgrade_status_print();
        return 0;
    }

    if (strcmp(argv[1], "confirm") == 0) {
        return mk_upgrade_confirm();
    }

    if (strcmp(argv[1], "golden-update") == 0) {
        return mk_upgrade_golden_update();
    }

    if (strcmp(argv[1], "version") == 0) {
        mk_upgrade_version_print();
        return 0;
    }

    if (argc < 3) {
        mk_printk("upgrade: missing path argument\n");
        return -1;
    }

    if (strcmp(argv[1], "boot") == 0) {
        return mk_upgrade_boot(argv[2]);
    }

    if (strcmp(argv[1], "kernel") == 0) {
        return mk_upgrade_kernel(argv[2]);
    }

    if (strcmp(argv[1], "app") == 0) {
        return mk_upgrade_app(argv[2]);
    }

    mk_printk("upgrade: unknown subcommand '%s'\n", argv[1]);
    return -1;
}

SHELL_EXPORT_CMD(SHELL_CMD_PERMISSION(0) | SHELL_CMD_TYPE(SHELL_TYPE_CMD_MAIN),
    upgrade, cmd_upgrade,
    "upgrade boot|kernel|app|status|confirm|golden-update|version");

#endif /* CONFIG_UPGRADE && CONFIG_SHELL */
