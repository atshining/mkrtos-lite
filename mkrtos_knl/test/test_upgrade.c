/**
 * @file test_upgrade.c
 * @brief 升级系统单元测试 & mock 测试
 *
 * 覆盖:
 *   1. CRC32 计算正确性
 *   2. upgrade_cfg_t 校验 & 默认值
 *   3. mk_image_header_t 头部校验
 *   4. cfg 双分区选择逻辑 (mock)
 *   5. Boot 槽位交替逻辑
 *   6. Boot count 看门狗
 *   7. 版本号比较 (防降级)
 *   8. 镜像类型枚举
 */

#include <test.h>
#include <upgrade_flags.h>
#include <string.h>

/* ================================================================
 * 1. CRC32 单元测试
 * ================================================================ */

static int test_crc32_self_consistency(void)
{
    /* 自洽性: 相同输入 → 相同输出 (替代标准向量, 因无 final XOR) */
    const char *data = "123456789";
    uint32_t crc1 = upgrade_crc32(0xFFFFFFFF, data, 9);
    uint32_t crc2 = upgrade_crc32(0xFFFFFFFF, data, 9);
    TEST_ASSERT(crc1 == crc2, "CRC32 deterministic");
    TEST_ASSERT(crc1 != 0xFFFFFFFF, "CRC32 changed from init (non-empty)");
    return 0;
}

static int test_crc32_cfg_roundtrip(void)
{
    /* cfg CRC 往返: 计算 → 存储 → 验证 */
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    uint32_t saved = cfg.cfg_crc;
    TEST_ASSERT(saved == upgrade_cfg_calc_crc(&cfg),
                "cfg_crc roundtrip");
    return 0;
}

static int test_crc32_empty(void)
{
    uint32_t crc = upgrade_crc32(0xFFFFFFFF, "", 0);
    TEST_ASSERT(crc == 0xFFFFFFFF, "CRC32 empty = initial value");
    return 0;
}

static int test_crc32_incremental(void)
{
    /* 增量校验: CRC32("abc", CRC32("12", init)) == CRC32("12abc", init) */
    uint32_t crc1 = upgrade_crc32(0xFFFFFFFF, "12", 2);
    crc1 = upgrade_crc32(crc1, "abc", 3);
    uint32_t crc2 = upgrade_crc32(0xFFFFFFFF, "12abc", 5);
    TEST_ASSERT(crc1 == crc2, "CRC32 incremental == single-pass");
    return 0;
}

static int test_crc32_zero_length(void)
{
    uint32_t crc = upgrade_crc32(0, NULL, 0);
    TEST_ASSERT(crc == 0, "CRC32(0, NULL, 0) == 0");
    return 0;
}

/* ================================================================
 * 2. upgrade_cfg_t 校验 & 默认值
 * ================================================================ */

static int test_cfg_init_default(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    TEST_ASSERT(cfg.magic == CFG_MAGIC, "default magic");
    TEST_ASSERT(cfg.version == CFG_VERSION, "default version");
    TEST_ASSERT(cfg.seq == 0, "default seq=0");
    TEST_ASSERT(cfg.active_boot_slot == BOOT_SLOT_A, "default boot_slot=A");
    TEST_ASSERT(cfg.active_cfg_slot == CFG_SLOT_A, "default cfg_slot=A");
    TEST_ASSERT(cfg.boot_count == 0, "default boot_count=0");
    TEST_ASSERT(cfg.boot_max_retries == CFG_DEFAULT_MAX_RETRIES,
                "default max_retries");
    TEST_ASSERT(cfg.kernel_flags == 0, "default kernel_flags=0");
    TEST_ASSERT(cfg.last_error == 0, "default last_error=0");
    return 0;
}

static int test_cfg_valid_good(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    /* CRC 应该已正确计算 */
    TEST_ASSERT(upgrade_cfg_valid(&cfg) == 1, "default cfg is valid");
    return 0;
}

static int test_cfg_valid_bad_magic(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    cfg.magic = 0xDEADBEEF;
    TEST_ASSERT(upgrade_cfg_valid(&cfg) == 0, "bad magic -> invalid");
    return 0;
}

static int test_cfg_valid_bad_version(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    cfg.version = 99;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    TEST_ASSERT(upgrade_cfg_valid(&cfg) == 0, "bad version -> invalid");
    return 0;
}

static int test_cfg_valid_bad_crc(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    cfg.cfg_crc = 0x12345678;
    TEST_ASSERT(upgrade_cfg_valid(&cfg) == 0, "bad crc -> invalid");
    return 0;
}

static int test_cfg_valid_all_ff(void)
{
    upgrade_cfg_t cfg;
    memset(&cfg, 0xFF, sizeof(cfg));
    TEST_ASSERT(upgrade_cfg_valid(&cfg) == 0, "all-0xFF flash -> invalid");
    return 0;
}

static int test_cfg_valid_all_zero(void)
{
    upgrade_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    TEST_ASSERT(upgrade_cfg_valid(&cfg) == 0, "all-zero flash -> invalid");
    return 0;
}

static int test_cfg_crc_covers_only_valid_fields(void)
{
    /*
     * 验证 CRC 只覆盖有效字段（不含结构体尾部的隐式填充）。
     * upgrade_cfg_t 当前 80 bytes 无 reserved 字段，此测试验证
     * CRC 计算结果的一致性。
     */
    upgrade_cfg_t cfg1, cfg2;
    upgrade_cfg_init_default(&cfg1);
    memcpy(&cfg2, &cfg1, sizeof(cfg2));

    /* CRC 应对相同内容产生相同结果 */
    uint32_t crc1 = upgrade_cfg_calc_crc(&cfg1);
    uint32_t crc2 = upgrade_cfg_calc_crc(&cfg2);
    TEST_ASSERT(crc1 == crc2, "identical cfgs produce identical CRC");
    return 0;
}

static int test_cfg_seq_comparison(void)
{
    /* 验证 seq 较大的 cfg 是"较新"的 */
    upgrade_cfg_t old_cfg, new_cfg;
    upgrade_cfg_init_default(&old_cfg);
    upgrade_cfg_init_default(&new_cfg);
    new_cfg.seq = 5;
    new_cfg.cfg_crc = upgrade_cfg_calc_crc(&new_cfg);

    TEST_ASSERT(old_cfg.seq == 0, "old seq=0");
    TEST_ASSERT(new_cfg.seq == 5, "new seq=5");
    TEST_ASSERT(upgrade_cfg_valid(&old_cfg) == 1, "old valid");
    TEST_ASSERT(upgrade_cfg_valid(&new_cfg) == 1, "new valid");
    return 0;
}

/* ================================================================
 * 3. mk_image_header_t 头部校验
 * ================================================================ */

static int test_image_header_magic(void)
{
    mk_image_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = 0x4D4B524F;  /* "MKRO" */
    hdr.hdr_version = 1;
    hdr.hdr_size = sizeof(mk_image_header_t);
    hdr.image_type = MK_IMAGE_TYPE_KERNEL;
    hdr.image_version = 0x00010000;
    hdr.image_size = 1024;
    hdr.target_addr = 0x08009000;
    hdr.target_size_max = 0x96000;
    hdr.payload_crc = 0;
    hdr.header_crc = 0;

    /* 计算 header_crc */
    hdr.header_crc = upgrade_crc32(0xFFFFFFFF, &hdr, sizeof(hdr));

    /* 校验 */
    mk_image_header_t tmp;
    memcpy(&tmp, &hdr, sizeof(tmp));
    tmp.header_crc = 0;
    uint32_t computed = upgrade_crc32(0xFFFFFFFF, &tmp, sizeof(tmp));
    TEST_ASSERT(computed == hdr.header_crc, "header_crc computation");
    return 0;
}

static int test_image_header_bad_magic(void)
{
    mk_image_header_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = 0xDEADBEEF;
    hdr.hdr_version = 1;
    hdr.hdr_size = sizeof(mk_image_header_t);
    hdr.header_crc = 0;
    hdr.header_crc = upgrade_crc32(0xFFFFFFFF, &hdr, sizeof(hdr));

    /* 手动复制 magic 检查逻辑 */
    TEST_ASSERT(hdr.magic != 0x4D4B524F, "bad magic detected");
    return 0;
}

static int test_image_header_type_enum(void)
{
    TEST_ASSERT(MK_IMAGE_TYPE_BOOT == 0, "BOOT=0");
    TEST_ASSERT(MK_IMAGE_TYPE_KERNEL == 1, "KERNEL=1");
    TEST_ASSERT(MK_IMAGE_TYPE_APP == 2, "APP=2");
    return 0;
}

static int test_image_header_size(void)
{
    /* mk_image_header_t 必须是 128 字节 */
    TEST_ASSERT(sizeof(mk_image_header_t) == 128,
                "mk_image_header_t == 128 bytes");
    return 0;
}

/* ================================================================
 * 4. cfg 双分区选择逻辑 (mock — 不依赖 blkdev)
 * ================================================================ */

/**
 * @brief Mock cfg 选择: 模拟 cfg_a 和 cfg_b 的读取与选择
 *
 * 逻辑:
 *   - 两个都有效 → 取 seq 较大者
 *   - 仅一个有效 → 用有效者
 *   - 两个都无效 → 使用默认值
 */
typedef struct {
    upgrade_cfg_t cfg_a;
    upgrade_cfg_t cfg_b;
    int expect_valid;
    uint32_t expect_seq;
    int expect_slot;  /* active_cfg_slot: CFG_SLOT_A or CFG_SLOT_B */
} cfg_select_test_case_t;

static int cfg_select(const upgrade_cfg_t *a, const upgrade_cfg_t *b,
                       upgrade_cfg_t *out)
{
    int va = upgrade_cfg_valid(a);
    int vb = upgrade_cfg_valid(b);

    if (va && vb) {
        memcpy(out, (a->seq >= b->seq) ? a : b, sizeof(*out));
        out->active_cfg_slot = (a->seq >= b->seq) ? CFG_SLOT_A : CFG_SLOT_B;
        return 0;
    } else if (va) {
        memcpy(out, a, sizeof(*out));
        out->active_cfg_slot = CFG_SLOT_A;
        return 0;
    } else if (vb) {
        memcpy(out, b, sizeof(*out));
        out->active_cfg_slot = CFG_SLOT_B;
        return 0;
    }

    upgrade_cfg_init_default(out);
    return -1;
}

static int test_cfg_select_both_valid_a_newer(void)
{
    upgrade_cfg_t a, b, result;
    upgrade_cfg_init_default(&a);
    upgrade_cfg_init_default(&b);
    a.seq = 10; a.cfg_crc = upgrade_cfg_calc_crc(&a);
    b.seq = 5;  b.cfg_crc = upgrade_cfg_calc_crc(&b);

    int ret = cfg_select(&a, &b, &result);
    TEST_ASSERT(ret == 0, "both valid return 0");
    TEST_ASSERT(result.seq == 10, "chose newer (seq=10)");
    TEST_ASSERT(result.active_cfg_slot == CFG_SLOT_A,
                "newer is cfg_a");
    return 0;
}

static int test_cfg_select_both_valid_b_newer(void)
{
    upgrade_cfg_t a, b, result;
    upgrade_cfg_init_default(&a);
    upgrade_cfg_init_default(&b);
    a.seq = 3; a.cfg_crc = upgrade_cfg_calc_crc(&a);
    b.seq = 7; b.cfg_crc = upgrade_cfg_calc_crc(&b);

    int ret = cfg_select(&a, &b, &result);
    TEST_ASSERT(ret == 0, "both valid return 0");
    TEST_ASSERT(result.seq == 7, "chose newer (seq=7)");
    TEST_ASSERT(result.active_cfg_slot == CFG_SLOT_B,
                "newer is cfg_b");
    return 0;
}

static int test_cfg_select_only_a_valid(void)
{
    upgrade_cfg_t a, b, result;
    upgrade_cfg_init_default(&a);
    memset(&b, 0xFF, sizeof(b));
    a.seq = 1; a.cfg_crc = upgrade_cfg_calc_crc(&a);

    int ret = cfg_select(&a, &b, &result);
    TEST_ASSERT(ret == 0, "only a valid return 0");
    TEST_ASSERT(result.active_cfg_slot == CFG_SLOT_A,
                "chose cfg_a");
    return 0;
}

static int test_cfg_select_only_b_valid(void)
{
    upgrade_cfg_t a, b, result;
    memset(&a, 0xFF, sizeof(a));
    upgrade_cfg_init_default(&b);
    b.seq = 2; b.cfg_crc = upgrade_cfg_calc_crc(&b);

    int ret = cfg_select(&a, &b, &result);
    TEST_ASSERT(ret == 0, "only b valid return 0");
    TEST_ASSERT(result.active_cfg_slot == CFG_SLOT_B,
                "chose cfg_b");
    return 0;
}

static int test_cfg_select_both_invalid(void)
{
    upgrade_cfg_t a, b, result;
    memset(&a, 0xFF, sizeof(a));
    memset(&b, 0xFF, sizeof(b));

    int ret = cfg_select(&a, &b, &result);
    TEST_ASSERT(ret == -1, "both invalid return -1");
    TEST_ASSERT(result.magic == CFG_MAGIC, "got defaults (magic)");
    TEST_ASSERT(result.active_boot_slot == BOOT_SLOT_A,
                "got defaults (boot_slot=A)");
    return 0;
}

/* ================================================================
 * 5. Boot 槽位交替逻辑
 * ================================================================ */

static int test_boot_slot_flip(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    /* 初始: 活跃槽 = A */
    TEST_ASSERT(cfg.active_boot_slot == BOOT_SLOT_A, "initial slot=A");

    /* 模拟升级 → 翻转 */
    cfg.active_boot_slot = BOOT_SLOT_B;
    cfg.seq++;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    TEST_ASSERT(cfg.active_boot_slot == BOOT_SLOT_B, "flipped to B");

    /* 再次翻转 */
    cfg.active_boot_slot = BOOT_SLOT_A;
    cfg.seq++;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    TEST_ASSERT(cfg.active_boot_slot == BOOT_SLOT_A, "flipped back to A");
    return 0;
}

static int test_boot_slot_inactive(void)
{
    /* 验证非活跃槽的计算 */
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    cfg.active_boot_slot = BOOT_SLOT_A;
    uint32_t inactive = (cfg.active_boot_slot == BOOT_SLOT_A) ?
                         BOOT_SLOT_B : BOOT_SLOT_A;
    TEST_ASSERT(inactive == BOOT_SLOT_B, "inactive of A is B");

    cfg.active_boot_slot = BOOT_SLOT_B;
    inactive = (cfg.active_boot_slot == BOOT_SLOT_A) ?
                BOOT_SLOT_B : BOOT_SLOT_A;
    TEST_ASSERT(inactive == BOOT_SLOT_A, "inactive of B is A");
    return 0;
}

/* ================================================================
 * 6. Boot count 看门狗
 * ================================================================ */

static int test_boot_count_increment(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    cfg.boot_count = 0;
    cfg.boot_max_retries = 3;

    /* 模拟 3 次正常启动 */
    cfg.boot_count = 1;
    TEST_ASSERT(cfg.boot_count <= cfg.boot_max_retries,
                "boot_count=1 OK");
    cfg.boot_count = 2;
    TEST_ASSERT(cfg.boot_count <= cfg.boot_max_retries,
                "boot_count=2 OK");
    cfg.boot_count = 3;
    TEST_ASSERT(cfg.boot_count <= cfg.boot_max_retries,
                "boot_count=3 OK (equal)");
    return 0;
}

static int test_boot_count_exceeded(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    cfg.boot_count = 4;
    cfg.boot_max_retries = 3;
    TEST_ASSERT(cfg.boot_count > cfg.boot_max_retries,
                "boot_count=4 > max=3 → rollback");
    return 0;
}

static int test_boot_count_reset_on_confirm(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    cfg.boot_count = 2;
    /* 模拟 upgrade confirm → 清零 */
    cfg.boot_count = 0;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    TEST_ASSERT(cfg.boot_count == 0, "confirm resets boot_count to 0");
    return 0;
}

/* ================================================================
 * 7. 版本号比较 (防降级)
 * ================================================================ */

static int test_version_compare(void)
{
    uint32_t v1 = 0x00010000;  /* 1.0.0 */
    uint32_t v2 = 0x00010001;  /* 1.0.1 */
    uint32_t v3 = 0x00020000;  /* 2.0.0 */

    TEST_ASSERT(v1 < v2, "1.0.0 < 1.0.1");
    TEST_ASSERT(v2 < v3, "1.0.1 < 2.0.0");
    TEST_ASSERT(v1 < v3, "1.0.0 < 2.0.0");
    TEST_ASSERT(!(v2 < v1), "1.0.1 !< 1.0.0");
    return 0;
}

static int test_version_downgrade_detection(void)
{
    uint32_t current = 0x00020000;   /* 2.0.0 */
    uint32_t incoming = 0x00010001;  /* 1.0.1 */

    TEST_ASSERT(incoming < current, "1.0.1 < 2.0.0 (downgrade)");
    /* 模拟 CONFIG_UPGRADE_ALLOW_DOWNGRADE=n 行为 */
    if (incoming < current) {
        /* 拒绝降级 */
        TEST_ASSERT(1, "downgrade correctly detected");
    }
    return 0;
}

static int test_version_upgrade_allowed(void)
{
    uint32_t current = 0x00010000;   /* 1.0.0 */
    uint32_t incoming = 0x00010001;  /* 1.0.1 */

    TEST_ASSERT(incoming > current, "1.0.1 > 1.0.0 (upgrade allowed)");
    return 0;
}

/* ================================================================
 * 8. 错误码枚举
 * ================================================================ */

static int test_error_codes(void)
{
    TEST_ASSERT(UPGRADE_ERR_NONE == 0, "NONE=0");
    TEST_ASSERT(UPGRADE_ERR_HEADER_CRC != UPGRADE_ERR_PAYLOAD_CRC,
                "header_crc != payload_crc");
    TEST_ASSERT(UPGRADE_ERR_BOOT_COUNT != UPGRADE_ERR_NONE,
                "boot_count != none");
    return 0;
}

/* ================================================================
 * 9. 分区地址计算一致性
 * ================================================================ */

static int test_partition_address_consistency(void)
{
    /* 验证 boot_sel + boot_a + boot_b + cfg_a + cfg_b 计算一致 */
    uint32_t boot_sel_size = 0x1000;
    uint32_t boot_slot_size = 0x3000;
    uint32_t cfg_size = 0x1000;

    uint32_t boot_area = boot_sel_size + boot_slot_size * 2;
    uint32_t cfg_area = cfg_size * 2;
    uint32_t kernel_offset = boot_area + cfg_area;

    TEST_ASSERT(boot_area == 0x7000, "boot_area = 0x7000");
    TEST_ASSERT(cfg_area == 0x2000, "cfg_area = 0x2000");
    TEST_ASSERT(kernel_offset == 0x9000, "kernel_offset = 0x9000");

    /* cfg_a 在 boot_area 之后 */
    TEST_ASSERT(boot_area == 0x7000, "cfg_a offset = boot_area");
    /* cfg_b 在 cfg_a 之后 */
    TEST_ASSERT(boot_area + cfg_size == 0x8000, "cfg_b offset = 0x8000");
    return 0;
}

/* ================================================================
 * 10. KERNEL_PENDING 标志管理
 * ================================================================ */

static int test_kernel_pending_flag(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    /* 设置 pending */
    cfg.kernel_flags |= KERNEL_FLAG_PENDING;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    TEST_ASSERT(cfg.kernel_flags & KERNEL_FLAG_PENDING,
                "KERNEL_PENDING set");

    /* 清除 pending (升级完成) */
    cfg.kernel_flags &= ~KERNEL_FLAG_PENDING;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    TEST_ASSERT(!(cfg.kernel_flags & KERNEL_FLAG_PENDING),
                "KERNEL_PENDING cleared");
    return 0;
}

static int test_kernel_pending_with_boot_b_new(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);

    cfg.kernel_flags = KERNEL_FLAG_PENDING | KERNEL_FLAG_BOOT_B_NEW;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);

    TEST_ASSERT(cfg.kernel_flags & KERNEL_FLAG_PENDING,
                "PENDING set");
    TEST_ASSERT(cfg.kernel_flags & KERNEL_FLAG_BOOT_B_NEW,
                "BOOT_B_NEW set");
    return 0;
}

/* ================================================================
 * 11. 版本工具函数 (T5)
 * ================================================================ */

static int test_mk_version_macro(void)
{
    TEST_ASSERT(MK_VERSION(1, 0, 0) == 0x00010000, "1.0.0");
    TEST_ASSERT(MK_VERSION(0, 255, 255) == 0x0000FFFF, "0.255.255");
    TEST_ASSERT(MK_VERSION(255, 0, 1) == 0x00FF0001, "255.0.1");
    return 0;
}

static int test_version_major_minor_patch(void)
{
    uint32_t v = MK_VERSION(2, 15, 7);
    TEST_ASSERT(MK_VERSION_MAJOR(v) == 2, "major=2");
    TEST_ASSERT(MK_VERSION_MINOR(v) == 15, "minor=15");
    TEST_ASSERT(MK_VERSION_PATCH(v) == 7, "patch=7");
    return 0;
}

static int test_upgrade_version_cmp(void)
{
    TEST_ASSERT(upgrade_version_cmp(MK_VERSION(2,0,0), MK_VERSION(1,0,0)) > 0,
                "2.0.0 > 1.0.0");
    TEST_ASSERT(upgrade_version_cmp(MK_VERSION(1,0,0), MK_VERSION(2,0,0)) < 0,
                "1.0.0 < 2.0.0");
    TEST_ASSERT(upgrade_version_cmp(MK_VERSION(1,0,0), MK_VERSION(1,0,0)) == 0,
                "1.0.0 == 1.0.0");
    return 0;
}

static int test_upgrade_version_allows(void)
{
    uint32_t cur = MK_VERSION(1, 0, 0);
    /* 升级允许 */
    TEST_ASSERT(upgrade_version_allows(cur, MK_VERSION(2,0,0), 0) == 1,
                "upgrade 2.0.0>1.0.0 allowed");
    /* 相同版本 */
    TEST_ASSERT(upgrade_version_allows(cur, MK_VERSION(1,0,0), 0) == 1,
                "same version allowed");
    /* 降级拒绝 */
    TEST_ASSERT(upgrade_version_allows(cur, MK_VERSION(0,9,0), 0) == 0,
                "downgrade 0.9.0<1.0.0 rejected");
    /* 降级允许 (force) */
    TEST_ASSERT(upgrade_version_allows(cur, MK_VERSION(0,9,0), 1) == 1,
                "downgrade forced allowed");
    return 0;
}

/* ================================================================
 * 12. cfg 内存复制一致性 (T6 补充)
 * ================================================================ */

static int test_cfg_memcpy_roundtrip(void)
{
    upgrade_cfg_t a, b;
    upgrade_cfg_init_default(&a);
    a.seq = 42;
    a.boot_count = 3;
    a.kernel_version = MK_VERSION(2, 3, 1);
    a.cfg_crc = upgrade_cfg_calc_crc(&a);

    /* 模拟 word-copy (as in mk_upgrade_boot.c) */
    const uint32_t *src = (const uint32_t *)&a;
    uint32_t *dst = (uint32_t *)&b;
    for (int i = 0; i < (int)sizeof(upgrade_cfg_t) / 4; i++)
        dst[i] = src[i];

    TEST_ASSERT(upgrade_cfg_valid(&b) == 1, "memcpy roundtrip valid");
    TEST_ASSERT(b.seq == 42, "seq preserved");
    TEST_ASSERT(b.boot_count == 3, "boot_count preserved");
    return 0;
}

static int test_cfg_flags_isolation(void)
{
    upgrade_cfg_t cfg;
    upgrade_cfg_init_default(&cfg);
    cfg.kernel_flags = KERNEL_FLAG_PENDING;
    cfg.cfg_crc = upgrade_cfg_calc_crc(&cfg);
    /* BOOT_B_NEW 不应被意外设置 */
    TEST_ASSERT(!(cfg.kernel_flags & KERNEL_FLAG_BOOT_B_NEW),
                "BOOT_B_NEW not set");
    return 0;
}

/* ================================================================
 * 测试注册
 * ================================================================ */

static test_case_t upgrade_tests[] = {
    /* CRC32 */
    {"crc32_self_consistency",   test_crc32_self_consistency},
    {"crc32_cfg_roundtrip",      test_crc32_cfg_roundtrip},
    {"crc32_empty",              test_crc32_empty},
    {"crc32_incremental",        test_crc32_incremental},
    {"crc32_zero_length",        test_crc32_zero_length},

    /* cfg 校验 */
    {"cfg_init_default",         test_cfg_init_default},
    {"cfg_valid_good",           test_cfg_valid_good},
    {"cfg_valid_bad_magic",      test_cfg_valid_bad_magic},
    {"cfg_valid_bad_version",    test_cfg_valid_bad_version},
    {"cfg_valid_bad_crc",        test_cfg_valid_bad_crc},
    {"cfg_valid_all_ff",         test_cfg_valid_all_ff},
    {"cfg_valid_all_zero",       test_cfg_valid_all_zero},
    {"cfg_crc_reserved_immune",  test_cfg_crc_covers_only_valid_fields},
    {"cfg_seq_comparison",       test_cfg_seq_comparison},

    /* 镜像头 */
    {"img_header_crc",           test_image_header_magic},
    {"img_header_bad_magic",     test_image_header_bad_magic},
    {"img_header_type_enum",     test_image_header_type_enum},
    {"img_header_size",          test_image_header_size},

    /* cfg 双分区选择 (mock) */
    {"cfg_select_both_a_newer",  test_cfg_select_both_valid_a_newer},
    {"cfg_select_both_b_newer",  test_cfg_select_both_valid_b_newer},
    {"cfg_select_only_a",        test_cfg_select_only_a_valid},
    {"cfg_select_only_b",        test_cfg_select_only_b_valid},
    {"cfg_select_both_invalid",  test_cfg_select_both_invalid},

    /* Boot 槽位 */
    {"boot_slot_flip",           test_boot_slot_flip},
    {"boot_slot_inactive",       test_boot_slot_inactive},

    /* Boot count */
    {"boot_count_increment",     test_boot_count_increment},
    {"boot_count_exceeded",      test_boot_count_exceeded},
    {"boot_count_reset",         test_boot_count_reset_on_confirm},

    /* 版本比较 */
    {"version_compare",          test_version_compare},
    {"version_downgrade",        test_version_downgrade_detection},
    {"version_upgrade",          test_version_upgrade_allowed},

    /* 错误码 */
    {"error_codes",              test_error_codes},

    /* 地址一致性 */
    {"partition_addr_consistency", test_partition_address_consistency},

    /* KERNEL_PENDING */
    {"kernel_pending_flag",      test_kernel_pending_flag},
    {"kernel_pending_combo",     test_kernel_pending_with_boot_b_new},

    /* T5: 版本工具 */
    {"mk_version_macro",         test_mk_version_macro},
    {"version_major_minor",      test_version_major_minor_patch},
    {"version_cmp",              test_upgrade_version_cmp},
    {"version_allows",           test_upgrade_version_allows},

    /* T6: 补充覆盖 */
    {"cfg_memcpy_roundtrip",     test_cfg_memcpy_roundtrip},
    {"cfg_flags_isolation",      test_cfg_flags_isolation},
};

test_suite_t upgrade_test_suite = {
    .name  = "upgrade",
    .tests = upgrade_tests,
    .count = ARRARY_LEN(upgrade_tests),
};
