/**
 * @file upgrade_flags.h
 * @brief 升级系统共享定义 (bootloader 与 kernel 共用)
 *
 * 本文件定义了：
 *   - cfg 分区数据结构 (upgrade_cfg_t)
 *   - 升级标志位
 *   - 镜像类型枚举
 *   - CRC32 工具函数
 *
 * cfg 双分区布局 (cfg_a @ 0x08007000, cfg_b @ 0x08008000):
 *   每个 4KB, 存相同的 upgrade_cfg_t 结构 + 保留区。
 *   读取时取 CRC 合法且 seq 较大者；写入时选 seq 较小者。
 */

#pragma once

#include <stdint.h>

/* ================================================================
 * 常量定义
 * ================================================================ */

/** cfg 分区大小 (与 flash0 块大小一致) */
#define CFG_PART_SIZE           4096

/** cfg 有效数据区大小 (CRC 覆盖范围, 19 个 uint32_t = 76 bytes) */
#define CFG_VALID_SIZE          (19 * sizeof(uint32_t))

/** cfg 魔数 "CROK" */
#define CFG_MAGIC               0x4B524F43

/** cfg 结构版本 */
#define CFG_VERSION             2

/** 默认最大启动重试次数 */
#define CFG_DEFAULT_MAX_RETRIES 3

/** boot 槽位标识 */
#define BOOT_SLOT_A             0
#define BOOT_SLOT_B             1

/** cfg 槽位标识 */
#define CFG_SLOT_A              0
#define CFG_SLOT_B              1

/* ================================================================
 * 升级标志位 (kernel_flags)
 * ================================================================ */

#define KERNEL_FLAG_PENDING     0x00000001  /* 有待激活的内核升级 */
#define KERNEL_FLAG_BOOT_B_NEW  0x00000002  /* boot_b 已写入新版本 */

/* ================================================================
 * 镜像类型
 * ================================================================ */

typedef enum {
    MK_IMAGE_TYPE_BOOT   = 0,
    MK_IMAGE_TYPE_KERNEL = 1,
    MK_IMAGE_TYPE_APP    = 2,
} mk_image_type_t;

/* ================================================================
 * 镜像头部 (128 bytes) — 位于升级包文件最前面
 * ================================================================ */

typedef struct {
    uint32_t magic;              /* 0x4D4B524F "MKRO" */
    uint32_t hdr_version;        /* 头部版本 = 1 */
    uint32_t hdr_size;           /* 头部大小 = 128 */
    uint32_t image_type;         /* mk_image_type_t: 0=boot, 1=kernel, 2=app */
    uint32_t image_version;      /* 固件版本号 (如 0x00010000 = v1.0.0) */
    uint32_t image_size;         /* payload 大小 (不含头部) */
    uint32_t payload_crc;        /* payload CRC32 */
    uint32_t header_crc;         /* 头部 CRC32 (本字段计算时按 0) */
    uint32_t target_addr;        /* 目标写入地址 */
    uint32_t target_size_max;    /* 目标分区最大大小 */
    uint8_t  reserved[16];
    char     version_str[32];    /* "v1.0.0-beta" */
    char     build_date[32];     /* "2026-06-25 12:00:00" */
} mk_image_header_t;

/* 编译期断言头部大小 */
// _Static_assert(sizeof(mk_image_header_t) == 128, "mk_image_header_t must be 128 bytes");

/* ================================================================
 * cfg 分区数据结构 (4096 bytes)
 * ================================================================ */

typedef struct {
    /* ====== 有效数据区 (CRC 覆盖范围: magic ~ last_error, 共 19 字段, 76 bytes) ====== */

    uint32_t magic;              /* 0x00  CFG_MAGIC */
    uint32_t version;            /* 0x04  cfg 结构版本 */
    uint32_t seq;                /* 0x08  单调递增序号 (判新 cfg_a/cfg_b 谁更新) */
    uint32_t active_boot_slot;   /* 0x0C  BOOT_SLOT_A / BOOT_SLOT_B */
    uint32_t active_cfg_slot;    /* 0x10  CFG_SLOT_A / CFG_SLOT_B (当前活跃) */
    uint32_t boot_count;         /* 0x14  启动计数 (看门狗回退) */
    uint32_t boot_max_retries;   /* 0x18  最大重试次数 (默认 3) */
    uint32_t boot_version_a;     /* 0x1C  boot_a 版本号 */
    uint32_t boot_version_b;     /* 0x20  boot_b 版本号 */
    uint32_t kernel_version;     /* 0x24  当前 kernel 版本 */
    uint32_t kernel_flags;       /* 0x28  bit0: KERNEL_PENDING, bit1: BOOT_B_NEW */
    uint32_t pending_kernel_ver; /* 0x2C  待激活 kernel 版本 */
    uint32_t pending_kernel_sz;  /* 0x30  待激活 kernel 大小 */
    uint32_t pending_kernel_crc; /* 0x34  待激活 kernel CRC32 */
    uint32_t bak_kernel_ver;     /* 0x38  kernel_bak 中备份的版本 */
    uint32_t bak_kernel_crc;     /* 0x3C  kernel_bak 中备份的 CRC32 */
    uint32_t golden_kernel_ver;  /* 0x40  金内核版本 */
    uint32_t golden_kernel_crc;  /* 0x44  金内核 CRC32 */
    uint32_t last_error;         /* 0x48  上次错误码 */

    /* ====== CRC (保护以上 19 个字段) ====== */
    uint32_t cfg_crc;            /* 0x4C  CRC32(magic .. last_error) */
} upgrade_cfg_t;  /* sizeof = 80 bytes, 读写仅 80B, 无保留区 */

/* ================================================================
 * 错误码
 * ================================================================ */

#define UPGRADE_ERR_NONE            0
#define UPGRADE_ERR_HEADER_CRC      1   /* 镜像头 CRC 错误 */
#define UPGRADE_ERR_PAYLOAD_CRC     2   /* payload CRC 错误 */
#define UPGRADE_ERR_WRITE_FLASH     3   /* Flash 写入失败 */
#define UPGRADE_ERR_VERIFY          4   /* 写入后校验失败 */
#define UPGRADE_ERR_NOSPACE         5   /* 目标分区空间不足 */
#define UPGRADE_ERR_TYPE_MISMATCH   6   /* 镜像类型不匹配 */
#define UPGRADE_ERR_CFG_CORRUPT     7   /* cfg 分区损坏 */
#define UPGRADE_ERR_BOOT_COUNT      8   /* 启动次数超限 */
#define UPGRADE_ERR_BACKUP_FAIL     9   /* 备份失败 */
#define UPGRADE_ERR_RESTORE_FAIL    10  /* 恢复失败 */

/* ================================================================
 * CRC32 (与 LittleFS lfs_crc 兼容, 多项式 0xedb88320)
 * ================================================================ */

static inline uint32_t upgrade_crc32(uint32_t crc, const void *buffer, size_t size)
{
    static const uint32_t rtable[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    const uint8_t *data = (const uint8_t *)buffer;
    for (size_t i = 0; i < size; i++) {
        crc = (crc >> 4) ^ rtable[(crc ^ (data[i] >> 0)) & 0xf];
        crc = (crc >> 4) ^ rtable[(crc ^ (data[i] >> 4)) & 0xf];
    }
    return crc;
}

/**
 * @brief 计算 cfg 有效数据区的 CRC32
 */
static inline uint32_t upgrade_cfg_calc_crc(const upgrade_cfg_t *cfg)
{
    return upgrade_crc32(0xFFFFFFFF, cfg, CFG_VALID_SIZE);
}

/* ================================================================
 * 版本号工具函数
 * ================================================================ */

/** 版本号构造: MAJOR<<16 | MINOR<<8 | PATCH */
#define MK_VERSION(major, minor, patch) \
    (((uint32_t)(major) << 16) | ((uint32_t)(minor) << 8) | (uint32_t)(patch))

#define MK_VERSION_MAJOR(v) (((uint32_t)(v) >> 16) & 0xFF)
#define MK_VERSION_MINOR(v) (((uint32_t)(v) >> 8) & 0xFF)
#define MK_VERSION_PATCH(v) ((uint32_t)(v) & 0xFF)

/** 版本比较: >0=newer, <0=older, 0=equal */
static inline int upgrade_version_cmp(uint32_t a, uint32_t b)
{
    return (a > b) ? 1 : ((a < b) ? -1 : 0);
}

/** 是否允许升级 (不降级检查) */
static inline int upgrade_version_allows(uint32_t current, uint32_t incoming,
                                          int allow_downgrade)
{
    if (allow_downgrade) return 1;
    return incoming >= current;
}

/**
 * @brief 校验 cfg 分区数据完整性
 * @return 1=有效, 0=损坏
 */
static inline int upgrade_cfg_valid(const upgrade_cfg_t *cfg)
{
    if (cfg->magic != CFG_MAGIC)
        return 0;
    if (cfg->version != CFG_VERSION)
        return 0;
    return cfg->cfg_crc == upgrade_cfg_calc_crc(cfg);
}

/**
 * @brief 初始化 cfg 为默认值
 */
static inline void upgrade_cfg_init_default(upgrade_cfg_t *cfg)
{
    cfg->magic            = CFG_MAGIC;
    cfg->version          = CFG_VERSION;
    cfg->seq              = 0;
    cfg->active_boot_slot = BOOT_SLOT_A;
    cfg->active_cfg_slot  = CFG_SLOT_A;
    cfg->boot_count       = 0;
    cfg->boot_max_retries = CFG_DEFAULT_MAX_RETRIES;
    cfg->boot_version_a   = 0;
    cfg->boot_version_b   = 0;
    cfg->kernel_version   = 0;
    cfg->kernel_flags     = 0;
    cfg->pending_kernel_ver = 0;
    cfg->pending_kernel_sz  = 0;
    cfg->pending_kernel_crc = 0;
    cfg->bak_kernel_ver   = 0;
    cfg->bak_kernel_crc   = 0;
    cfg->golden_kernel_ver = 0;
    cfg->golden_kernel_crc = 0;
    cfg->last_error       = 0;
    cfg->cfg_crc          = upgrade_cfg_calc_crc(cfg);
}
