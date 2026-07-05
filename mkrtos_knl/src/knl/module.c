/**
 * @file module.c
 * @brief 内核模块动态加载 — 对标 Linux kernel/module/main.c
 *
 * 五阶段加载管线:
 *   1. layout_and_allocate  — 定位 Flash + 分配 RAM
 *   2. simplify_symbols      — 解析外部符号 (name_table → mk_find_symbol)
 *   3. apply_relocations     — R_ARM_RELATIVE 重定位
 *   4. complete_formation    — 加入全局链表
 *   5. do_init_module        — 调用 init, 设置 LIVE
 *
 * 状态机: UNFORMED → COMING → LIVE → GOING
 * 引用计数: try_module_get (仅 LIVE) / module_put
 */

#include <util.h>
#if IS_ENABLED(CONFIG_MODULE)

#include <types.h>
#include <module.h>
#include <export_sym.h>
#include <err.h>
#include <printk.h>
#include <vfs.h>
#include <appfs_vfs.h>
#include <fcntl.h>
#include <xprintf.h>
#include <string.h>
#include <knl/version.h>
#include <kmem.h>
#include <mutex.h>
#include <auto_call.h>

/* ================================================================
 * ARM 重定位常量
 * ================================================================ */

#define R_ARM_RELATIVE  23
#define R_TYPE(x)       ((x) & 0xff)

/* ================================================================
 * 全局状态
 * ================================================================ */

static mk_slist_head_t g_mod_list = SLIST_HEAD_INIT(g_mod_list);
static mk_mutex_t g_mod_mutex;  /* 保护 g_mod_list + state/ref 访问 */

/* exportSym 段的运行时排序副本 */
static mk_export_sym_t *g_symtab = NULL;
static int g_symtab_count = 0;

/* ================================================================
 * forward declarations — 五阶段管线
 * ================================================================ */

static int layout_and_allocate(const char *name, const mk_module_header_t *hdr,
                               const void *flash_addr, mk_module_t **out);
static int simplify_symbols(const mk_module_header_t *hdr,
                            const void *flash_addr, void *ram_base);
static void apply_relocations(const mk_module_header_t *hdr,
                              const void *text_base, void *ram_base);
static int complete_formation(mk_module_t *mod);
static int do_init_module(mk_module_t *mod, const void *text_base,
                          uint32_t init_off);
static void free_module(mk_module_t *mod);

/* ================================================================
 * 模块查找 (内部, 调用者已持锁)
 * ================================================================ */

static mk_module_t *find_by_name_locked(const char *name)
{
    mk_module_t *mod;
    mk_slist_foreach(mod, &g_mod_list, node)
    {
        if (strcmp(mod->name, name) == 0)
            return mod;
    }
    return NULL;
}

/* ================================================================
 * 符号查找表初始化 — 对标 Linux ksymtab 排序
 * ================================================================ */

void mk_export_sym_init(void)
{
    int count = (int)(_export_sym_end - _export_sym_start);
    if (count <= 0)
        return;

    /* 拷贝符号表到可排序数组 */
    g_symtab = (mk_export_sym_t *)mk_kmem_alloc(
        (size_t)count * sizeof(mk_export_sym_t));
    if (!g_symtab)
        return;

    memcpy(g_symtab, _export_sym_start, (size_t)count * sizeof(mk_export_sym_t));
    g_symtab_count = count;

    /* 插入排序 — n<256, O(n²)≈32K 次比较, 远小于 1ms */
    for (int i = 1; i < count; i++) {
        mk_export_sym_t tmp = g_symtab[i];
        int j = i - 1;
        while (j >= 0 && strcmp(g_symtab[j].name, tmp.name) > 0) {
            g_symtab[j + 1] = g_symtab[j];
            j--;
        }
        g_symtab[j + 1] = tmp;
    }
}

const mk_export_sym_t *mk_find_symbol(const char *name)
{
    if (!g_symtab || g_symtab_count <= 0)
        return NULL;

    /* 二分查找 */
    int lo = 0, hi = g_symtab_count - 1;
    while (lo <= hi)
    {
        int mid = (lo + hi) / 2;
        int cmp = strcmp(g_symtab[mid].name, name);
        if (cmp == 0)
            return &g_symtab[mid];
        else if (cmp < 0)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}

int mk_export_sym_count(void)
{
    return g_symtab_count;
}

/* ================================================================
 * 公开 API
 * ================================================================ */

void mk_module_init(void)
{
    mk_mutex_init(&g_mod_mutex);
    mk_export_sym_init();
    mk_printk("module: subsystem initialized, %d exported symbols\n",
              g_symtab_count);
}

MK_INIT_STAGE1(mk_module_init);

/* ================================================================
 * mk_module_load — 对标 Linux init_module / finit_module
 * ================================================================ */

int mk_module_load(const char *name)
{
    mk_module_header_t *hdr_flash;
    mk_appfs_file_addr_t file_addr;
    mk_module_t *mod = NULL;
    char path[64];
    int fd, ret;

    if (!name || !name[0])
        return -EINVAL;

    /* ---- 打开模块文件 ---- */
    xsnprintf(path, sizeof(path), "/app/%s.mod", name);
    fd = mk_vfs_open(path, O_RDONLY);
    if (fd < 0)
    {
        mk_printk("module %s: open %s failed %d\n", name, path, fd);
        return fd;
    }

    ret = mk_vfs_ioctl(fd, MK_APPFS_IOC_GET_FILE_ADDR, &file_addr);
    mk_vfs_close(fd);
    if (ret < 0)
    {
        mk_printk("module %s: ioctl failed %d\n", name, ret);
        return ret;
    }

    /* ---- 读取并校验头部 ---- */
    hdr_flash = (mk_module_header_t *)file_addr.addr;
    if (memcmp(hdr_flash->magic, MK_MODULE_MAGIC, 8) != 0)
    {
        mk_printk("module %s: invalid magic\n", name);
        return -ENOEXEC;
    }

    /* vermagic 检查 — 对标 Linux vermagic/modversions */
    if (hdr_flash->version != MKRTOS_VERSION_NUM)
    {
        mk_printk("module %s: version mismatch (module=0x%lx kernel=0x%lx)\n",
                  name, (unsigned long)hdr_flash->version,
                  (unsigned long)MKRTOS_VERSION_NUM);
        return -EINVAL;
    }

    /* ---- 检查同名模块是否已加载 ---- */
    mk_mutex_lock(&g_mod_mutex);
    if (find_by_name_locked(name)) {
        mk_mutex_unlock(&g_mod_mutex);
        mk_printk("module %s: already loaded\n", name);
        return -EEXIST;
    }
    mk_mutex_unlock(&g_mod_mutex);

    /* ---- 阶段 1: layout_and_allocate ---- */
    ret = layout_and_allocate(name, hdr_flash, (const void *)file_addr.addr, &mod);
    if (ret < 0)
        return ret;

    /* ---- 阶段 2: apply_relocations (先修正内部地址) ---- */
    apply_relocations(hdr_flash, mod->text_base, mod->ram_base);

    /* ---- 阶段 3: simplify_symbols (再解析外部符号, 覆盖 GOT) ---- */
    ret = simplify_symbols(hdr_flash, (const void *)file_addr.addr, mod->ram_base);
    if (ret < 0)
    {
        free_module(mod);
        return ret;
    }

    /* ---- 阶段 4+5: 持锁加入链表 → 调用 init → 设置 LIVE → 解锁 ---- */
    ret = complete_formation(mod);
    if (ret < 0) {
        free_module(mod);
        return ret;
    }
    ret = do_init_module(mod, mod->text_base, hdr_flash->init_off);
    if (ret < 0) {
        mk_slist_del(&mod->node);
        mk_mutex_unlock(&g_mod_mutex);
        free_module(mod);
        return ret;
    }
    mk_mutex_unlock(&g_mod_mutex);

    mk_printk("module %s: loaded, text=0x%lx data=0x%lx size=%u\n",
              name, (unsigned long)mod->text_base,
              (unsigned long)mod->ram_base, (unsigned)mod->ram_size);
    return 0;
}

/* ================================================================
 * 阶段 1: layout_and_allocate — 对标 Linux layout_and_allocate
 * ================================================================ */

static int layout_and_allocate(const char *name, const mk_module_header_t *hdr,
                               const void *flash_addr, mk_module_t **out)
{
    mk_module_t *mod;
    size_t data_size, bss_size, text_size, name_table_size;
    uint32_t data_offset, text_offset;
    void *ram_base;
    const uint8_t *flash_data;

    text_size       = hdr->text_size;
    data_size       = hdr->data_size;
    bss_size        = hdr->bss_size;
    name_table_size = hdr->name_table_size;
    text_offset     = hdr->text_offset;
    data_offset     = hdr->data_offset;

    /* 分配内核对象 */
    mod = (mk_module_t *)mk_kmem_alloc_named(sizeof(mk_module_t), "mod");
    if (!mod)
        return -ENOMEM;

    /* 分配 RAM (仅 data + bss) — text 通过 Flash XIP 执行 */
    {
        size_t total_ram = data_size + bss_size;
        if (total_ram > 0)
        {
            ram_base = mk_kmem_alloc_named(total_ram, "mod");
            if (!ram_base)
            {
                mk_kmem_free(mod);
                return -ENOMEM;
            }
        }
        else
        {
            ram_base = NULL;
        }
    }

    /* 拷贝 .data 从 Flash → RAM (GOT/import table) */
    if (data_size > 0)
    {
        flash_data = (const uint8_t *)flash_addr +
                     sizeof(mk_module_header_t) + name_table_size + data_offset;
        memcpy(ram_base, flash_data, data_size);
    }

    /* 清零 .bss */
    if (bss_size > 0)
    {
        memset((uint8_t *)ram_base + data_size, 0, bss_size);
    }

    /* 填充 mk_module_t */
    strncpy(mod->name, name, MK_MODULE_NAME_MAX - 1);
    mod->name[MK_MODULE_NAME_MAX - 1] = '\0';
    /* text 在 Flash 中 XIP 执行 */
    mod->text_base = (const uint8_t *)flash_addr +
                     sizeof(mk_module_header_t) + name_table_size + text_offset;
    /* ram_base 指向 data 段 (GOT/import table 在 data 开头) */
    mod->ram_base  = ram_base;
    mod->ram_size  = data_size + bss_size;
    mod->exit_fn   = (hdr->exit_off != 0)
                     ? (void (*)(void))((const uint8_t *)mod->text_base + hdr->exit_off)
                     : NULL;
    mk_ref_counter_init(&mod->ref);
    mod->state     = MK_MOD_STATE_COMING;
    mk_slist_init(&mod->node);

    *out = mod;
    return 0;
}

/* ================================================================
 * 阶段 2: simplify_symbols — 对标 Linux simplify_symbols
 *
 * 遍历 name_table, 将未定义符号 (SHN_UNDEF) 解析为内核地址。
 * name_table 格式:
 *   [uint32_t count] [mk_mod_name_entry_t entries[count]] [string_pool]
 * ================================================================ */

static int simplify_symbols(const mk_module_header_t *hdr,
                            const void *flash_addr, void *ram_base)
{
    /*
     * XIP stub 模式: 填充 import table。
     * gen_stubs.py 按字母序生成 stub，每个对应 GOT offset = index * 4。
     * 此处按同顺序填入所有导出符号的函数地址。
     */
    if (ram_base) {
        int n = mk_export_sym_count();
        /* import table: 256 槽位 (module.lds 定义) */
        if (n > 256) n = 256;
        void **import = (void **)ram_base;
        for (int i = 0; i < n; i++) {
            import[i] = g_symtab[i].addr;
        }
    }

    /* name_table 处理 — 内核全局变量 GOT 解析
     * 函数调用走 import table + stub, 变量访问走 GOT + name_table */
    if (hdr->name_table_size > 0) {
        const uint8_t *nt = (const uint8_t *)flash_addr + sizeof(mk_module_header_t);
        uint32_t cnt = *(const uint32_t *)nt;
        const mk_mod_name_entry_t *ents = (const mk_mod_name_entry_t *)(nt + sizeof(uint32_t));
        const char *pool = (const char *)(ents + cnt);

        for (uint32_t i = 0; i < cnt; i++) {
            const char *sym_name = pool + ents[i].name_offset;
            int32_t offset = (int32_t)ents[i].got_offset;
            const mk_export_sym_t *esym = mk_find_symbol(sym_name);
            if (!esym) {
                mk_printk("module: unresolved '%s'\n", sym_name);
                return -ENOENT;
            }
            if (offset >= 0) {
                /* GOT_BREL 偏移相对 GOT 起点, GOT 在 import table 后 1024 字节 */
                uint32_t adj = (offset < 1024) ? (offset + 1024) : (uint32_t)offset;
                void **slot = (void **)((uint8_t *)ram_base + adj);
                *slot = esym->addr;
            }
        }
    }

    (void)flash_addr;
    return 0;
}

/* ================================================================
 * 阶段 3: apply_relocations — 对标 Linux apply_relocate_add
 *
 * 处理模块内部的 R_ARM_RELATIVE 重定位。
 * .rel 表在 Flash (只读), 修正目标在 RAM .data 中 (可写)。
 * 参考: reloc.c (用户态) 相同算法。
 * ================================================================ */

static void apply_relocations(const mk_module_header_t *hdr,
                              const void *text_base, void *ram_base)
{
    const uint32_t *rel;
    const uint32_t *rel_end;
    uint32_t data_start = hdr->data_start;
    uint32_t text_start = hdr->text_start;
    umword_t ram_off  = (umword_t)ram_base  - data_start;
    umword_t text_off = (umword_t)text_base - text_start;

    if (hdr->rel_start >= hdr->rel_end)
        return;  /* 无重定位条目 */

    rel     = (const uint32_t *)((const uint8_t *)text_base + hdr->rel_start);
    rel_end = (const uint32_t *)((const uint8_t *)text_base + hdr->rel_end);

    /* .rel 表每对 {offset, info} 占 8 字节 */
    for (; rel < rel_end; rel += 2)
    {
        uint32_t rel_offset = rel[0];
        uint32_t rel_info   = rel[1];

        if (R_TYPE(rel_info) != R_ARM_RELATIVE)
            continue;

        /* 修正目标 = ram_base + (rel_offset - data_start)
         * rel_offset 已包含 import table 偏移 (GOT VMA = data_start + import_size) */
        uint32_t target_off = rel_offset - data_start;
        uint32_t *target    = (uint32_t *)((uint8_t *)ram_base + target_off);
        uint32_t val        = *target;

        if (val >= data_start)
        {
            /* 数据引用 → 修正到 RAM 地址 */
            *target = val + (uint32_t)ram_off;
        }
        else
        {
            /* 代码引用 → 修正到 Flash 地址 */
            *target = val + (uint32_t)text_off;
        }
    }
}

/* ================================================================
 * 阶段 4: complete_formation — 对标 Linux complete_formation
 * ================================================================ */

static int complete_formation(mk_module_t *mod)
{
    mk_mutex_lock(&g_mod_mutex);
    /* 再次检查同名模块 (TOCTOU 保护: mk_module_load 的检查与这里之间可能被并发) */
    if (find_by_name_locked(mod->name)) {
        mk_mutex_unlock(&g_mod_mutex);
        return -EEXIST;
    }
    mk_slist_add_append(&g_mod_list, &mod->node);
    /* lock held — caller must unlock after setting LIVE */
    return 0;
}

/* ================================================================
 * 阶段 5: do_init_module — 对标 Linux do_init_module
 * ================================================================ */

/* 在 R9 指向 base 的上下文中调用 fn, 返回 fn 的返回值 */
__attribute__((naked)) static int call_with_r9(int (*fn)(void), void *base)
{
    __asm__ volatile(
        "push {r9, lr}\n\t"
        "mov  r9, r1\n\t"      /* r1 = base */
        "blx  r0\n\t"          /* r0 = fn, result in r0 */
        "pop  {r9, pc}\n\t"
    );
}

static int do_init_module(mk_module_t *mod, const void *text_base,
                          uint32_t init_off)
{
    if (init_off == 0) {
        mod->state = MK_MOD_STATE_LIVE;
        return 0;
    }

    /* init 函数在锁外调用 (避免死锁), 但此时模块已在链表 COMING 状态 */
    int (*init_fn)(void) = (int (*)(void))((const uint8_t *)text_base + init_off);

    /* 短暂放锁, 调用 init, 再持锁设置 LIVE */
    mk_mutex_unlock(&g_mod_mutex);
    int ret = call_with_r9(init_fn, mod->ram_base);
    mk_mutex_lock(&g_mod_mutex);

    if (ret < 0) {
        mk_printk("module %s: init failed %d\n", mod->name, ret);
        return ret;
    }

    mod->state = MK_MOD_STATE_LIVE;
    return 0;
}

/* call_exit_with_r9: 等同于 call_with_r9, 忽略返回值 */
#define call_exit_with_r9(fn, base) ((void)call_with_r9((int(*)(void))(fn), (base)))

/* ================================================================
 * free_module — 对标 Linux free_module (错误回滚)
 * ================================================================ */

static void free_module(mk_module_t *mod)
{
    if (!mod)
        return;
    if (mod->ram_base)
        mk_kmem_free(mod->ram_base);
    mk_kmem_free(mod);
}

/* ================================================================
 * mk_module_unload — 对标 Linux delete_module
 * ================================================================ */

int mk_module_unload(const char *name)
{
    mk_module_t *mod;

    if (!name || !name[0])
        return -EINVAL;

    mk_mutex_lock(&g_mod_mutex);

    mod = find_by_name_locked(name);
    if (!mod)
    {
        mk_mutex_unlock(&g_mod_mutex);
        mk_printk("module %s: not found\n", name);
        return -ENOENT;
    }

    if (mod->state != MK_MOD_STATE_LIVE)
    {
        mk_mutex_unlock(&g_mod_mutex);
        mk_printk("module %s: not LIVE (state=%d)\n", name, mod->state);
        return -ENOENT;
    }

    /* 设置 GOING 阻止新引用 */
    mod->state = MK_MOD_STATE_GOING;

    /* 检查引用计数 (初始 ref=0, mk_module_get 后才会变 1) */
    if (mk_ref_counter_val(&mod->ref) > 0)
    {
        mod->state = MK_MOD_STATE_LIVE;  /* 回滚 */
        mk_mutex_unlock(&g_mod_mutex);
        mk_printk("module %s: busy (ref=%d)\n", name,
                  mk_ref_counter_val(&mod->ref));
        return -EBUSY;
    }

    /* 从链表移除 */
    mk_slist_del(&mod->node);
    mk_mutex_unlock(&g_mod_mutex);

    /* 调用 exit 函数 (设置 R9 后调用, 反注册驱动) */
    if (mod->exit_fn)
    {
        call_exit_with_r9(mod->exit_fn, mod->ram_base);
    }

    /* 释放 RAM, 释放模块对象 */
    free_module(mod);

    mk_printk("module %s: unloaded\n", name);
    return 0;
}

/* ================================================================
 * mk_module_get — 对标 Linux try_module_get
 * ================================================================ */

bool_t mk_module_get(const char *name, mk_module_t **out)
{
    mk_module_t *mod;

    if (!out)
        return FALSE;
    *out = NULL;

    mk_mutex_lock(&g_mod_mutex);
    mod = find_by_name_locked(name);
    if (!mod || mod->state != MK_MOD_STATE_LIVE)
    {
        mk_mutex_unlock(&g_mod_mutex);
        return FALSE;
    }
    mk_ref_counter_inc(&mod->ref);
    *out = mod;
    mk_mutex_unlock(&g_mod_mutex);
    return TRUE;
}

/* ================================================================
 * mk_module_put — 对标 Linux module_put
 * ================================================================ */

void mk_module_put(mk_module_t *mod)
{
    if (mod)
        mk_ref_counter_dec(&mod->ref);
}

/* ================================================================
 * mk_module_foreach
 * ================================================================ */

void mk_module_foreach(void (*cb)(mk_module_t *mod, void *arg), void *arg)
{
    mk_module_t *mod;

    if (!cb)
        return;

    mk_mutex_lock(&g_mod_mutex);
    mk_slist_foreach(mod, &g_mod_list, node)
    {
        cb(mod, arg);
    }
    mk_mutex_unlock(&g_mod_mutex);
}

/* 全局测试变量 — 验证模块可访问内核全局变量 */
int mk_test_var = 0x12345678;
MK_EXPORT_SYMBOL(mk_test_var);

#endif /* CONFIG_MODULE */
