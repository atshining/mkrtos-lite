/**
 * @file upgrade_cfg.c
 * @brief cfg 双分区原子读写实现
 *
 * cfg_a 和 cfg_b 各占 1 个 Flash block (4KB), 通过 blkdev 访问。
 *
 * 读取策略:
 *   1. 读 cfg_a → 校验 CRC + magic
 *   2. 读 cfg_b → 校验 CRC + magic
 *   3. 取 CRC 合法且 seq 较大者 → 作为有效 cfg
 *   4. 若仅一个合法 → 用合法者, 并自动修复损坏的
 *   5. 若两个都不合法 → 使用默认值
 *
 * 写入策略:
 *   1. 读两个 cfg, 选 seq 较小或 CRC 损坏的槽位
 *   2. seq = max(cfg_a.seq, cfg_b.seq) + 1
 *   3. 擦除 → 写入 → 读回校验
 *   4. 若失败, 尝试另一个槽位
 */

#include <util.h>
#if IS_ENABLED(CONFIG_UPGRADE)

#include <upgrade.h>
#include <upgrade_flags.h>
#include <blkdev.h>
#include <printk.h>
#include <string.h>
#include <kmem.h>

/* cfg 分区 blkdev 设备名 */
#define CFG_A_DEV  "flash0_cfg_a"
#define CFG_B_DEV  "flash0_cfg_b"

/**
 * @brief 从 blkdev 读取 cfg 分区数据
 */
static int cfg_read_dev(const char *dev_name, upgrade_cfg_t *cfg)
{
    mk_blkdev_t *dev;
    int ret;

    dev = mk_blkdev_find(dev_name);
    if (!dev) {
        mk_printk("upgrade_cfg: device '%s' not found\n", dev_name);
        return -1;
    }

    ret = mk_blkdev_read(dev, 0, 0, cfg, sizeof(upgrade_cfg_t));
    mk_blkdev_put(dev);

    if (ret < 0) {
        mk_printk("upgrade_cfg: read '%s' failed: %d\n", dev_name, ret);
        return -1;
    }

    return 0;
}

/**
 * @brief 原子写入 cfg 分区 (erase + write + verify)
 */
static int cfg_write_dev(const char *dev_name, const upgrade_cfg_t *cfg)
{
    mk_blkdev_t *dev;
    int ret;
    upgrade_cfg_t verify;

    dev = mk_blkdev_find(dev_name);
    if (!dev) {
        mk_printk("upgrade_cfg: device '%s' not found for write\n", dev_name);
        return -1;
    }

    /* 擦除 */
    ret = mk_blkdev_erase(dev, 0);
    if (ret < 0) {
        mk_printk("upgrade_cfg: erase '%s' failed: %d\n", dev_name, ret);
        mk_blkdev_put(dev);
        return -1;
    }

    /* 写入 */
    ret = mk_blkdev_write(dev, 0, 0, cfg, sizeof(upgrade_cfg_t));
    if (ret < 0) {
        mk_printk("upgrade_cfg: write '%s' failed: %d\n", dev_name, ret);
        mk_blkdev_put(dev);
        return -1;
    }

    /* 读回校验 */
    ret = mk_blkdev_read(dev, 0, 0, &verify, sizeof(upgrade_cfg_t));
    mk_blkdev_put(dev);

    if (ret < 0) {
        mk_printk("upgrade_cfg: verify read '%s' failed: %d\n", dev_name, ret);
        return -1;
    }

    if (memcmp(cfg, &verify, sizeof(upgrade_cfg_t)) != 0) {
        mk_printk("upgrade_cfg: verify '%s' mismatch\n", dev_name);
        return -1;
    }

    return 0;
}

/**
 * @brief 读取有效 cfg 配置
 */
int mk_upgrade_cfg_read(upgrade_cfg_t *cfg)
{
    upgrade_cfg_t cfg_a, cfg_b;
    int valid_a, valid_b;

    /* 读取两个 cfg */
    if (cfg_read_dev(CFG_A_DEV, &cfg_a) < 0)
        memset(&cfg_a, 0xFF, sizeof(cfg_a));
    if (cfg_read_dev(CFG_B_DEV, &cfg_b) < 0)
        memset(&cfg_b, 0xFF, sizeof(cfg_b));

    valid_a = upgrade_cfg_valid(&cfg_a);
    valid_b = upgrade_cfg_valid(&cfg_b);

    /* 选择策略 */
    if (valid_a && valid_b) {
        /* 两个都有效, 选 seq 较大的 */
        if (cfg_a.seq >= cfg_b.seq)
            memcpy(cfg, &cfg_a, sizeof(upgrade_cfg_t));
        else
            memcpy(cfg, &cfg_b, sizeof(upgrade_cfg_t));
        cfg->active_cfg_slot = (cfg_a.seq >= cfg_b.seq) ? CFG_SLOT_A : CFG_SLOT_B;
        return 0;
    } else if (valid_a) {
        /* 仅 cfg_a 有效 — 延迟修复到首次 mk_upgrade_cfg_write */
        memcpy(cfg, &cfg_a, sizeof(upgrade_cfg_t));
        cfg->active_cfg_slot = CFG_SLOT_A;
        mk_printk("upgrade_cfg: cfg_b corrupted (will repair on first write)\n");
        return 0;
    } else if (valid_b) {
        /* 仅 cfg_b 有效 — 延迟修复到首次 mk_upgrade_cfg_write */
        memcpy(cfg, &cfg_b, sizeof(upgrade_cfg_t));
        cfg->active_cfg_slot = CFG_SLOT_B;
        mk_printk("upgrade_cfg: cfg_a corrupted (will repair on first write)\n");
        return 0;
    }

    /* 两个都损坏 — 仅使用 RAM 默认值, 不写 Flash (init 阶段 Flash 可能未就绪) */
    mk_printk("upgrade_cfg: both cfg partitions corrupted, using defaults (RAM only)\n");
    upgrade_cfg_init_default(cfg);
    cfg->last_error = UPGRADE_ERR_CFG_CORRUPT;

    return -1;
}

/**
 * @brief 写入 cfg 配置 (选 seq 较小/CRC 损坏的槽位)
 */
int mk_upgrade_cfg_write(const upgrade_cfg_t *cfg)
{
    upgrade_cfg_t cfg_a, cfg_b;
    int valid_a, valid_b;
    const char *target;
    int ret;

    /* 计算要写入的 cfg 的 CRC */
    upgrade_cfg_t new_cfg;
    memcpy(&new_cfg, cfg, sizeof(upgrade_cfg_t));
    new_cfg.cfg_crc = upgrade_cfg_calc_crc(&new_cfg);

    /* 读取现有两个 cfg */
    if (cfg_read_dev(CFG_A_DEV, &cfg_a) < 0)
        memset(&cfg_a, 0xFF, sizeof(cfg_a));
    if (cfg_read_dev(CFG_B_DEV, &cfg_b) < 0)
        memset(&cfg_b, 0xFF, sizeof(cfg_b));

    valid_a = upgrade_cfg_valid(&cfg_a);
    valid_b = upgrade_cfg_valid(&cfg_b);

    /* 选择写入目标: 优先选损坏的, 其次选 seq 较小的 */
    if (!valid_a) {
        target = CFG_A_DEV;
    } else if (!valid_b) {
        target = CFG_B_DEV;
    } else if (cfg_a.seq <= cfg_b.seq) {
        target = CFG_A_DEV;
    } else {
        target = CFG_B_DEV;
    }

    ret = cfg_write_dev(target, &new_cfg);
    if (ret < 0) {
        /* 失败则尝试另一个 */
        const char *alt = (strcmp(target, CFG_A_DEV) == 0) ? CFG_B_DEV : CFG_A_DEV;
        mk_printk("upgrade_cfg: write to '%s' failed, trying '%s'\n", target, alt);
        ret = cfg_write_dev(alt, &new_cfg);
    }

    return ret;
}

#endif /* CONFIG_UPGRADE */
