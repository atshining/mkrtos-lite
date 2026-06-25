/**
 * @file boot_sel.c
 * @brief Boot 选择器 — 最小化代码，位于 0x08000000 (4KB)，出厂烧录永不升级
 *
 * 仅使用编译期常量，不依赖 .data/.bss 初始化。
 */
#include <stdint.h>

/* 全部由 CONFIG 宏驱动，也可硬编码 (boot_sel 不依赖 autoconf.h 也能工作) */
#ifdef CONFIG_SYS_TEXT_ADDR
#define FLASH_BASE  CONFIG_SYS_TEXT_ADDR
#define RAM_BASE    CONFIG_SYS_DATA_ADDR
#define RAM_SIZE    CONFIG_SYS_DATA_SIZE
#define BOOT_A_ADDR (FLASH_BASE + CONFIG_BOOTSEL_TEXT_SIZE)
#define BOOT_B_ADDR (FLASH_BASE + CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE)
#define CFG_A_ADDR  (FLASH_BASE + CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2)
#define CFG_B_ADDR  (FLASH_BASE + CONFIG_BOOTSEL_TEXT_SIZE + CONFIG_BOOTSTRAP_TEXT_SIZE * 2 + 0x1000)
#else
#define FLASH_BASE 0x08000000
#define RAM_BASE   0x20000000
#define RAM_SIZE   0x100000
#define BOOT_A_ADDR 0x08001000
#define BOOT_B_ADDR 0x08004000
#define CFG_A_ADDR  0x08007000
#define CFG_B_ADDR  0x08008000
#endif

#define CFG_MAGIC       0x4B524F43
#define CFG_VALID_SIZE  76
#define CFG_VERSION     1
#define BOOT_SLOT_A     0
#define BOOT_SLOT_B     1

typedef struct {
    uint32_t magic, version, seq, active_boot_slot, active_cfg_slot;
    uint32_t boot_count, boot_max_retries, boot_version_a, boot_version_b;
    uint32_t kernel_version, kernel_flags;
    uint32_t pending_kernel_ver, pending_kernel_sz, pending_kernel_crc;
    uint32_t bak_kernel_ver, bak_kernel_crc;
    uint32_t golden_kernel_ver, golden_kernel_crc, last_error, cfg_crc;
} cfg_t;

static uint32_t crc32(uint32_t crc, const void *buf, size_t size)
{
    static const uint32_t t[16] = {
        0x00000000,0x1db71064,0x3b6e20c8,0x26d930ac,
        0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,
        0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c,
    };
    const uint8_t *d = (const uint8_t *)buf;
    for (size_t i = 0; i < size; i++) {
        crc = (crc>>4)^t[(crc^(d[i]>>0))&0xf];
        crc = (crc>>4)^t[(crc^(d[i]>>4))&0xf];
    }
    return crc;
}

static int cfg_valid(const cfg_t *c) {
    return c->magic == CFG_MAGIC && c->version == CFG_VERSION
        && c->cfg_crc == crc32(0xFFFFFFFF, c, CFG_VALID_SIZE);
}

static int vt_ok(uint32_t a) {
    uint32_t sp = *(volatile uint32_t *)a;
    uint32_t pc = *(volatile uint32_t *)(a + 4);
    if (sp < RAM_BASE || sp > RAM_BASE + RAM_SIZE) return 0;
    if (!(pc & 1)) return 0;
    return 1;
}

typedef void (*efn_t)(void *arg);

static void __attribute__((noreturn)) jump_to(uint32_t addr, void *arg)
{
    uint32_t jmp = *(volatile uint32_t *)(addr + 4);
    __asm volatile("cpsid i" :: );
    uint32_t sp = *(volatile uint32_t *)addr;
    __asm volatile("mov sp, %0" :: "r"(sp));
    efn_t e = (efn_t)(jmp | 1);
    e(arg);
    while(1)  __asm__("wfi");
}

void __attribute__((noreturn)) boot_sel_main(void)
{
    const cfg_t *ca = (const cfg_t *)CFG_A_ADDR;
    const cfg_t *cb = (const cfg_t *)CFG_B_ADDR;
    int va = cfg_valid(ca), vb = cfg_valid(cb);
    uint32_t slot = BOOT_SLOT_A;

    if (va && vb)
        slot = (ca->seq >= cb->seq) ? ca->active_boot_slot : cb->active_boot_slot;
    else if (va) slot = ca->active_boot_slot;
    else if (vb) slot = cb->active_boot_slot;

    uint32_t ba = (slot == BOOT_SLOT_A) ? BOOT_A_ADDR : BOOT_B_ADDR;
    if (vt_ok(ba)) jump_to(ba, (void *)0);

    uint32_t alt = (slot == BOOT_SLOT_A) ? BOOT_B_ADDR : BOOT_A_ADDR;
    if (vt_ok(alt)) jump_to(alt, (void *)0);

    while(1) __asm__("wfi");
}
