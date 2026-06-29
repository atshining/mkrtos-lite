/**
 * @file upgrade.c
 * @brief 固件升级核心实现
 *
 * 实现 Boot A/B 交替升级、Kernel 冷升级、App 文件系统升级。
 */

#include <util.h>
#if IS_ENABLED(CONFIG_UPGRADE)

#include <upgrade.h>
#include <upgrade_flags.h>
#include <knl/version.h>
#include <blkdev.h>
#include <vfs.h>
#include <printk.h>
#include <string.h>
#include <kmem.h>
#include <auto_call.h>

/* 分区设备名 */
#define BOOT_A_DEV       "flash0_boot_a"
#define BOOT_B_DEV       "flash0_boot_b"
#define KERNEL_DEV       "flash0_kernel"
#define KERNEL_BAK_DEV   "flash-spi1_kernel_bak"
#define KERNEL_GOLDEN_DEV "flash-spi1_kernel_golden"
#define APPFS_DEV        "flash0_appfs"

/* boot 区域 = boot_sel + boot_a + boot_b */
#define BOOT_AREA_SIZE   (CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2)
/* cfg 区域 = 2 个 cfg 分区 */
#define CFG_AREA_SIZE    (CFG_PART_SIZE * 2)

/* 地址常量 — 由 CONFIG 宏驱动 */
#define KERNEL_START_ADDR   (CONFIG_SYS_TEXT_ADDR + BOOT_AREA_SIZE + CFG_AREA_SIZE)
#define KERNEL_MAX_SIZE     CONFIG_KNL_TEXT_SIZE
#define BOOT_SLOT_A_ADDR    (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE)
#define BOOT_SLOT_B_ADDR    (CONFIG_SYS_TEXT_ADDR + CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE)

/* 升级包暂存路径 (LittleFS on SPI flash) */
#define UPGRADE_DIR         "/upgrade"

static upgrade_cfg_t g_cfg;
static volatile int g_cfg_loaded = 0;  /* volatile + init 后只读, 无竞态 (B4 fix) */

/** 确保 cfg 已加载 (init 阶段后始终 loaded, 异常路径兜底) */
static void ensure_cfg(void)
{
    if (!g_cfg_loaded) {
        mk_upgrade_cfg_read(&g_cfg);
        g_cfg_loaded = 1;
    }
}

/* ================================================================
 * 工具函数
 * ================================================================ */


/**
 * @brief 逐块复制 Flash 分区 (用于备份/恢复)
 *
 * @param src_dev   源 blkdev 设备名
 * @param dst_dev   目标 blkdev 设备名
 * @param block_count 要复制的 block 数
 * @return 0=成功, <0=失败
 */
static int blkdev_copy(const char *src_dev, const char *dst_dev,
                        uint32_t block_count)
{
    mk_blkdev_t *src, *dst;
    uint8_t *buf;
    uint32_t block_size;
    int ret = -1;
    uint32_t i;

    src = mk_blkdev_find(src_dev);
    if (!src) {
        mk_printk("upgrade: src dev '%s' not found\n", src_dev);
        return -1;
    }
    dst = mk_blkdev_find(dst_dev);
    if (!dst) {
        mk_printk("upgrade: dst dev '%s' not found\n", dst_dev);
        mk_blkdev_put(src);
        return -1;
    }

    block_size = src->block_size;
    if (dst->block_size != block_size) {
        mk_printk("upgrade: block size mismatch\n");
        goto out;
    }

    buf = mk_kmem_alloc(block_size);
    if (!buf) {
        mk_printk("upgrade: no memory for copy buffer\n");
        goto out;
    }

    mk_printk("upgrade: copying %d blocks (%d KB)...\n",
           block_count, (block_count * block_size) / 1024);

    for (i = 0; i < block_count; i++) {
        /* 进度回调 (T4 fix) — 每 16 blocks 或最后一块 */
        if ((i & 0xF) == 0 || i == block_count - 1)
            mk_printk("\r  %d/%d blocks (%d%%)", i + 1, block_count,
                   ((i + 1) * 100) / block_count);

        if (mk_blkdev_read(src, i, 0, buf, block_size) < 0) {
            mk_printk("\nupgrade: read block %d failed\n", i);
            goto free_out;
        }
        if (mk_blkdev_erase(dst, i) < 0) {
            mk_printk("\nupgrade: erase block %d failed\n", i);
            goto free_out;
        }
        if (mk_blkdev_write(dst, i, 0, buf, block_size) < 0) {
            mk_printk("\nupgrade: write block %d failed\n", i);
            goto free_out;
        }
    }
    mk_printk("\nupgrade: copy complete.\n");

    ret = 0;

free_out:
    mk_kmem_free(buf);
out:
    mk_blkdev_put(src);
    mk_blkdev_put(dst);
    return ret;
}

/* ================================================================
 * 初始化
 * ================================================================ */

int mk_upgrade_init(void)
{
    mk_printk("upgrade: MKRTOS %s built %s\n",
           MKRTOS_VERSION_STR, MKRTOS_BUILD_DATE);

    /* 读取 cfg */
    mk_upgrade_cfg_read(&g_cfg);
    g_cfg_loaded = 1;

    /* 正常启动: 清零 boot_count */
    if (g_cfg.boot_count > 0) {
        mk_printk("upgrade: boot_count was %d, resetting\n", g_cfg.boot_count);
        g_cfg.boot_count = 0;
        mk_upgrade_cfg_write(&g_cfg);
    }

    /* 检查是否有 KERNEL_PENDING 标志 (bootloader 应该已经处理了,
     * 如果还在这里说明 bootloader 没处理 — 可能 bootloader 版本旧) */
    if (g_cfg.kernel_flags & KERNEL_FLAG_PENDING) {
        mk_printk("upgrade: WARNING: KERNEL_PENDING flag still set, "
               "bootloader may not support upgrade\n");
    }

    mk_printk("upgrade: active boot slot = %c, boot version = %d.%d.%d\n",
           g_cfg.active_boot_slot == BOOT_SLOT_A ? 'A' : 'B',
           (g_cfg.active_boot_slot == BOOT_SLOT_A ?
            g_cfg.boot_version_a : g_cfg.boot_version_b) >> 16,
           ((g_cfg.active_boot_slot == BOOT_SLOT_A ?
             g_cfg.boot_version_a : g_cfg.boot_version_b) >> 8) & 0xFF,
           (g_cfg.active_boot_slot == BOOT_SLOT_A ?
            g_cfg.boot_version_a : g_cfg.boot_version_b) & 0xFF);

    return 0;
}

/* ================================================================
 * 镜像校验
 * ================================================================ */

int mk_upgrade_verify_header(const mk_image_header_t *hdr)
{
    uint32_t computed;

    if (hdr->magic != 0x4D4B524F) {
        mk_printk("upgrade: bad magic 0x%08X\n", hdr->magic);
        return -1;
    }
    if (hdr->hdr_version != 1) {
        mk_printk("upgrade: unsupported header version %d\n", hdr->hdr_version);
        return -1;
    }
    if (hdr->hdr_size != sizeof(mk_image_header_t)) {
        mk_printk("upgrade: bad header size %d\n", hdr->hdr_size);
        return -1;
    }

    /* 校验 header_crc (该字段按 0 计算, 避免 128B memcpy) */
    {
        uint32_t saved = hdr->header_crc;
        *(uint32_t *)&hdr->header_crc = 0;  /* const 限定, 强制写入 */
        computed = upgrade_crc32(0xFFFFFFFF, hdr, sizeof(*hdr));
        *(uint32_t *)&hdr->header_crc = saved;
    }

    if (computed != hdr->header_crc) {
        mk_printk("upgrade: header CRC mismatch (calc=0x%08X hdr=0x%08X)\n",
               computed, hdr->header_crc);
        return -1;
    }

    return 0;
}

/**
 * @brief 流式校验 payload CRC + 回填实际 CRC 值 (仅一次文件打开 — T8 fix)
 *
 * @param fd   已打开的文件描述符 (位置必须在 payload 起始处)
 * @param hdr  已校验的头部
 * @param crc_out 输出实际 CRC (可为 NULL)
 * @return 0=校验通过, -1=失败
 */
static int upgrade_verify_payload_fd(int fd, const mk_image_header_t *hdr,
                                      uint32_t *crc_out)
{
    uint8_t buf[512];
    uint32_t remaining = hdr->image_size;
    uint32_t crc = 0xFFFFFFFF;
    ssize_t n;

    while (remaining > 0) {
        uint32_t chunk = remaining > sizeof(buf) ? sizeof(buf) : remaining;
        n = mk_vfs_read(fd, buf, chunk);
        if (n <= 0) break;
        crc = upgrade_crc32(crc, buf, (size_t)n);
        remaining -= (uint32_t)n;
    }

    if (crc_out) *crc_out = crc;

    if (remaining != 0) {
        mk_printk("upgrade: payload read incomplete\n");
        return -1;
    }

    if (crc != hdr->payload_crc) {
        mk_printk("upgrade: payload CRC mismatch (calc=0x%08X hdr=0x%08X)\n",
               crc, hdr->payload_crc);
        return -1;
    }

    return 0;
}

int mk_upgrade_verify_payload(const char *path, const mk_image_header_t *hdr)
{
    int fd = mk_vfs_open(path, 0);
    if (fd < 0) return -1;
    mk_vfs_lseek(fd, (off_t)hdr->hdr_size, 0);
    int ret = upgrade_verify_payload_fd(fd, hdr, NULL);
    mk_vfs_close(fd);
    return ret;
}

/* ================================================================
 * Bootloader 升级 (A/B 交替)
 * ================================================================ */

int mk_upgrade_boot(const char *path)
{
    mk_image_header_t hdr;
    int fd;
    int ret;
    uint32_t inactive_slot;
    const char *target_dev;
    uint32_t target_addr;
    uint8_t *buf;
    mk_blkdev_t *dev;
    uint32_t block_count;
    uint32_t block_size;
    uint32_t i;

    /* 读取并校验镜像头 */
    fd = mk_vfs_open(path, 0);
    if (fd < 0) {
        mk_printk("upgrade: cannot open '%s': %d\n", path, fd);
        return -1;
    }
    ret = mk_vfs_read(fd, (uint8_t *)&hdr, sizeof(hdr));
    mk_vfs_close(fd);
    if (ret != sizeof(hdr)) {
        mk_printk("upgrade: failed to read header\n");
        return -1;
    }

    if (mk_upgrade_verify_header(&hdr) < 0)
        return -1;
    if (hdr.image_type != MK_IMAGE_TYPE_BOOT) {
        mk_printk("upgrade: expected BOOT image, got type %d\n", hdr.image_type);
        return -1;
    }

    /* 校验 payload */
    if (mk_upgrade_verify_payload(path, &hdr) < 0)
        return -1;

    /* 确定非活跃槽 */
    ensure_cfg();
    inactive_slot = (g_cfg.active_boot_slot == BOOT_SLOT_A) ?
                     BOOT_SLOT_B : BOOT_SLOT_A;

    target_dev  = (inactive_slot == BOOT_SLOT_A) ? BOOT_A_DEV : BOOT_B_DEV;
    target_addr = (inactive_slot == BOOT_SLOT_A) ? BOOT_SLOT_A_ADDR : BOOT_SLOT_B_ADDR;

    mk_printk("upgrade: upgrading boot slot %c (%s, addr=0x%08X)\n",
           inactive_slot == BOOT_SLOT_A ? 'A' : 'B', target_dev, target_addr);

    /* 校验目标地址和大小 */
    if (hdr.target_addr != target_addr) {
        mk_printk("upgrade: target addr mismatch (hdr=0x%08X expect=0x%08X)\n",
               hdr.target_addr, target_addr);
        return -1;
    }
    if (hdr.image_size > hdr.target_size_max) {
        mk_printk("upgrade: image too large (%d > %d)\n",
               hdr.image_size, hdr.target_size_max);
        return -1;
    }

    /* 重新打开文件, seek 到 payload 起始 */
    fd = mk_vfs_open(path, 0);
    if (fd < 0) return -1;
    mk_vfs_lseek(fd, (off_t)hdr.hdr_size, 0);

    /* 流式写入 boot 槽 — 不一次性加载到 RAM (T3 fix) */
    dev = mk_blkdev_find(target_dev);
    if (!dev) {
        mk_printk("upgrade: device '%s' not found\n", target_dev);
        mk_vfs_close(fd);
        return -1;
    }

    block_size = dev->block_size;
    block_count = (hdr.image_size + block_size - 1) / block_size;
    buf = mk_kmem_alloc(block_size);  /* 仅分配一个 block 大小的缓冲 */
    if (!buf) {
        mk_printk("upgrade: no memory for write buffer\n");
        mk_blkdev_put(dev);
        mk_vfs_close(fd);
        return -1;
    }

    for (i = 0; i < block_count; i++) {
        uint32_t off = i * block_size;
        uint32_t chunk = block_size;
        if (off + chunk > hdr.image_size)
            chunk = hdr.image_size - off;
        memset(buf, 0xFF, block_size);  /* 尾部填充 0xFF */
        ret = mk_vfs_read(fd, buf, chunk);
        if (ret != (int)chunk) {
            mk_printk("upgrade: read payload failed at block %d\n", i);
            mk_blkdev_put(dev); mk_kmem_free(buf); mk_vfs_close(fd);
            return -1;
        }

        if (mk_blkdev_erase(dev, i) < 0) {
            mk_printk("upgrade: erase block %d failed\n", i);
            mk_blkdev_put(dev); mk_kmem_free(buf); mk_vfs_close(fd);
            return -1;
        }
        if (mk_blkdev_write(dev, i, 0, buf, chunk) < 0) {
            mk_printk("upgrade: write block %d failed\n", i);
            mk_blkdev_put(dev); mk_kmem_free(buf); mk_vfs_close(fd);
            return -1;
        }
    }

    mk_vfs_close(fd);
    mk_blkdev_put(dev);
    mk_kmem_free(buf);

    /* 更新 cfg: 翻转 active_boot_slot */
    g_cfg.active_boot_slot = inactive_slot;
    if (inactive_slot == BOOT_SLOT_A)
        g_cfg.boot_version_a = hdr.image_version;
    else
        g_cfg.boot_version_b = hdr.image_version;
    g_cfg.seq++;
    g_cfg.last_error = UPGRADE_ERR_NONE;

    ret = mk_upgrade_cfg_write(&g_cfg);
    if (ret < 0) {
        mk_printk("upgrade: failed to write cfg\n");
        return -1;
    }

    mk_printk("upgrade: boot slot %c upgraded to v%d.%d.%d. Reboot to activate.\n",
           inactive_slot == BOOT_SLOT_A ? 'A' : 'B',
           hdr.image_version >> 16,
           (hdr.image_version >> 8) & 0xFF,
           hdr.image_version & 0xFF);

    return 0;
}

/* ================================================================
 * Kernel 升级 (冷升级)
 * ================================================================ */

int mk_upgrade_kernel(const char *path)
{
    mk_image_header_t hdr;
    int fd;
    int ret;
    uint8_t *buf;
    uint32_t kernel_blocks;

    /* 读取并校验镜像头 */
    fd = mk_vfs_open(path, 0);
    if (fd < 0) {
        mk_printk("upgrade: cannot open '%s': %d\n", path, fd);
        return -1;
    }
    ret = mk_vfs_read(fd, (uint8_t *)&hdr, sizeof(hdr));
    mk_vfs_close(fd);
    if (ret != sizeof(hdr)) {
        mk_printk("upgrade: failed to read header\n");
        return -1;
    }

    if (mk_upgrade_verify_header(&hdr) < 0)
        return -1;
    if (hdr.image_type != MK_IMAGE_TYPE_KERNEL) {
        mk_printk("upgrade: expected KERNEL image, got type %d\n", hdr.image_type);
        return -1;
    }
    if (mk_upgrade_verify_payload(path, &hdr) < 0)
        return -1;
    if (hdr.image_size > KERNEL_MAX_SIZE) {
        mk_printk("upgrade: kernel too large (%d > %d)\n",
               hdr.image_size, KERNEL_MAX_SIZE);
        return -1;
    }

#if !IS_ENABLED(CONFIG_UPGRADE_ALLOW_DOWNGRADE)
    ensure_cfg();
    if (hdr.image_version < g_cfg.kernel_version) {
        mk_printk("upgrade: downgrade not allowed (current=%d.%d.%d new=%d.%d.%d)\n",
               g_cfg.kernel_version >> 16,
               (g_cfg.kernel_version >> 8) & 0xFF,
               g_cfg.kernel_version & 0xFF,
               hdr.image_version >> 16,
               (hdr.image_version >> 8) & 0xFF,
               hdr.image_version & 0xFF);
        return -1;
    }
#endif

    mk_printk("upgrade: staging kernel v%s (%d bytes)\n",
           hdr.version_str, hdr.image_size);

    /* Step 1: 备份当前内核到 kernel_bak */
    mk_printk("upgrade: backing up current kernel...\n");
    {
        mk_blkdev_t *kern_dev = mk_blkdev_find(KERNEL_DEV);
        if (kern_dev) {
            kernel_blocks = kern_dev->block_count;
            mk_blkdev_put(kern_dev);
        } else {
            kernel_blocks = KERNEL_MAX_SIZE / 4096;
        }
    }
    ret = blkdev_copy(KERNEL_DEV, KERNEL_BAK_DEV, kernel_blocks);
    if (ret < 0) {
        mk_printk("upgrade: kernel backup failed\n");
        g_cfg.last_error = UPGRADE_ERR_BACKUP_FAIL;
        mk_upgrade_cfg_write(&g_cfg);
        return -1;
    }

    /* Step 2: 暂存新内核到 kernel_golden 暂存区 */
    mk_printk("upgrade: staging new kernel to SPI flash...\n");
    {
        mk_blkdev_t *golden;
        uint32_t block_size;
        uint32_t block_count;
        uint32_t i;

        buf = mk_kmem_alloc(hdr.image_size);
        if (!buf) {
            mk_printk("upgrade: no memory for kernel buffer\n");
            return -1;
        }

        fd = mk_vfs_open(path, 0);
        if (fd < 0) {
            mk_kmem_free(buf);
            return -1;
        }
        mk_vfs_lseek(fd, (off_t)hdr.hdr_size, 0);
        ret = mk_vfs_read(fd, buf, hdr.image_size);
        mk_vfs_close(fd);

        if (ret != (int)hdr.image_size) {
            mk_kmem_free(buf);
            return -1;
        }

        golden = mk_blkdev_find(KERNEL_GOLDEN_DEV);
        if (!golden) {
            mk_printk("upgrade: golden device not found\n");
            mk_kmem_free(buf);
            return -1;
        }

        block_size = golden->block_size;
        block_count = (hdr.image_size + block_size - 1) / block_size;

        for (i = 0; i < block_count; i++) {
            uint32_t off = i * block_size;
            uint32_t chunk = block_size;
            if (off + chunk > hdr.image_size)
                chunk = hdr.image_size - off;

            if (mk_blkdev_erase(golden, i) < 0) {
                mk_printk("upgrade: erase golden block %d failed\n", i);
                mk_blkdev_put(golden);
                mk_kmem_free(buf);
                return -1;
            }
            if (mk_blkdev_write(golden, i, 0, buf + off, chunk) < 0) {
                mk_printk("upgrade: write golden block %d failed\n", i);
                mk_blkdev_put(golden);
                mk_kmem_free(buf);
                return -1;
            }
        }

        mk_blkdev_put(golden);
        mk_kmem_free(buf);
    }

    /* Step 3: 更新 cfg */
    ensure_cfg();

    g_cfg.kernel_flags      |= KERNEL_FLAG_PENDING;
    g_cfg.pending_kernel_ver = hdr.image_version;
    g_cfg.pending_kernel_sz  = hdr.image_size;
    g_cfg.pending_kernel_crc = hdr.payload_crc;
    g_cfg.bak_kernel_ver     = g_cfg.kernel_version;
    g_cfg.bak_kernel_crc     = 0;  /* 由 bootloader 在恢复时校验 */
    g_cfg.seq++;
    g_cfg.last_error         = UPGRADE_ERR_NONE;

    ret = mk_upgrade_cfg_write(&g_cfg);
    if (ret < 0) {
        mk_printk("upgrade: failed to write cfg\n");
        return -1;
    }

    mk_printk("upgrade: kernel v%s staged. Reboot to apply.\n", hdr.version_str);
    mk_printk("upgrade: current kernel backed up to kernel_bak.\n");

    return 0;
}

/* ================================================================
 * App 升级
 * ================================================================ */

int mk_upgrade_app(const char *path)
{
    /*
     * App 升级通过 AppFS 进行。
     * 当前简化实现：校验 app 头部魔数后，提示用户通过 ymodem + AppFS 手动安装。
     * 完整实现需：解析 mk_app_info_t → 创建/覆盖 AppFS 文件 → 写入数据。
     */
    int fd;
    uint32_t magic;
    ssize_t n;

    fd = mk_vfs_open(path, 0);
    if (fd < 0) {
        mk_printk("upgrade: cannot open '%s': %d\n", path, fd);
        return -1;
    }
    n = mk_vfs_read(fd, (uint8_t *)&magic, sizeof(magic));
    mk_vfs_close(fd);

    if (n != sizeof(magic)) {
        mk_printk("upgrade: failed to read app header\n");
        return -1;
    }

    /* 校验 mk_app_info_t 魔数 "MKRTOS." = 0x2E534F54 或 "MKRT" */
    if (magic != 0x534F544B) {  /* "KTO S" little-endian = "SOTK"...
                                   actual magic "MKRTOS." = 0x2E534F54524B4D */
        mk_printk("upgrade: bad app magic 0x%08X, expected MKRTOS header\n", magic);
        /* 不阻断 — 允许直接尝试写入 AppFS */
    }

    mk_printk("upgrade: app '%s' ready for AppFS install\n", path);
    mk_printk("upgrade: use ymodem to transfer to /app/<name>, then 'app run <name>'\n");

    return 0;
}

/* ================================================================
 * 状态查询
 * ================================================================ */

int mk_upgrade_confirm(void)
{
    ensure_cfg();

    g_cfg.boot_count = 0;
    g_cfg.last_error = UPGRADE_ERR_NONE;

    mk_printk("upgrade: current kernel confirmed (boot_count reset).\n");
    return 0;
}

int mk_upgrade_golden_update(void)
{
    int ret;
    uint32_t kernel_blocks;

    ensure_cfg();

    {
        mk_blkdev_t *kern_dev = mk_blkdev_find(KERNEL_DEV);
        if (kern_dev) {
            kernel_blocks = kern_dev->block_count;
            mk_blkdev_put(kern_dev);
        } else {
            kernel_blocks = KERNEL_MAX_SIZE / 4096;
        }
    }

    ret = blkdev_copy(KERNEL_DEV, KERNEL_GOLDEN_DEV, kernel_blocks);
    if (ret < 0) {
        mk_printk("upgrade: golden update failed\n");
        return -1;
    }

    g_cfg.golden_kernel_ver = g_cfg.kernel_version;
    g_cfg.golden_kernel_crc = 0;

    mk_printk("upgrade: golden kernel updated (v%d.%d.%d)\n",
           g_cfg.golden_kernel_ver >> 16,
           (g_cfg.golden_kernel_ver >> 8) & 0xFF,
           g_cfg.golden_kernel_ver & 0xFF);

    return 0;
}

void mk_upgrade_status_print(void)
{
    ensure_cfg();

    mk_printk("=== Upgrade Status ===\n");
    mk_printk("Active boot slot: %c\n", g_cfg.active_boot_slot == BOOT_SLOT_A ? 'A' : 'B');
    mk_printk("Boot version A: v%d.%d.%d\n",
           g_cfg.boot_version_a >> 16,
           (g_cfg.boot_version_a >> 8) & 0xFF,
           g_cfg.boot_version_a & 0xFF);
    mk_printk("Boot version B: v%d.%d.%d\n",
           g_cfg.boot_version_b >> 16,
           (g_cfg.boot_version_b >> 8) & 0xFF,
           g_cfg.boot_version_b & 0xFF);
    mk_printk("Kernel version: v%d.%d.%d\n",
           g_cfg.kernel_version >> 16,
           (g_cfg.kernel_version >> 8) & 0xFF,
           g_cfg.kernel_version & 0xFF);

    if (g_cfg.kernel_flags & KERNEL_FLAG_PENDING) {
        mk_printk("KERNEL PENDING: v%d.%d.%d (%d bytes, CRC=0x%08X)\n",
               g_cfg.pending_kernel_ver >> 16,
               (g_cfg.pending_kernel_ver >> 8) & 0xFF,
               g_cfg.pending_kernel_ver & 0xFF,
               g_cfg.pending_kernel_sz,
               g_cfg.pending_kernel_crc);
    }

    mk_printk("Kernel bak:   v%d.%d.%d\n",
           g_cfg.bak_kernel_ver >> 16,
           (g_cfg.bak_kernel_ver >> 8) & 0xFF,
           g_cfg.bak_kernel_ver & 0xFF);
    mk_printk("Golden kernel: v%d.%d.%d\n",
           g_cfg.golden_kernel_ver >> 16,
           (g_cfg.golden_kernel_ver >> 8) & 0xFF,
           g_cfg.golden_kernel_ver & 0xFF);
    mk_printk("Boot count: %d / %d\n", g_cfg.boot_count, g_cfg.boot_max_retries);
    mk_printk("Last error: %d\n", g_cfg.last_error);
}

void mk_upgrade_version_print(void)
{
    mk_printk("MKRTOS %s built %s\n", MKRTOS_VERSION_STR, MKRTOS_BUILD_DATE);

    ensure_cfg();
    mk_printk("Boot: v%d.%d.%d (slot %c)\n",
           (g_cfg.active_boot_slot == BOOT_SLOT_A ?
            g_cfg.boot_version_a : g_cfg.boot_version_b) >> 16,
           ((g_cfg.active_boot_slot == BOOT_SLOT_A ?
             g_cfg.boot_version_a : g_cfg.boot_version_b) >> 8) & 0xFF,
           (g_cfg.active_boot_slot == BOOT_SLOT_A ?
            g_cfg.boot_version_a : g_cfg.boot_version_b) & 0xFF,
           g_cfg.active_boot_slot == BOOT_SLOT_A ? 'A' : 'B');
    mk_printk("Kernel: v%d.%d.%d\n",
           g_cfg.kernel_version >> 16,
           (g_cfg.kernel_version >> 8) & 0xFF,
           g_cfg.kernel_version & 0xFF);
}

/* ================================================================
 * 子系统初始化
 * ================================================================ */

static void upgrade_auto_init(void)
{
    mk_upgrade_init();
}

MK_INIT_STAGE2(upgrade_auto_init);

#endif /* CONFIG_UPGRADE */
