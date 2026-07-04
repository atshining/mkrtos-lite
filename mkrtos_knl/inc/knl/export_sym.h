/**
 * @file export_sym.h
 * @brief 内核符号导出机制 — 对标 Linux ksymtab
 *
 * 通过 linker section 技巧将导出符号收集到 "exportSym" 段，
 * 链接脚本提供 _export_sym_start / _export_sym_end sentinel 符号。
 *
 * 使用方式:
 *   MK_EXPORT_SYMBOL(mk_printk);
 *   MK_EXPORT_SYMBOL(mk_chardev_register);
 *
 * 运行时 mk_export_sym_init() 将符号表排序后，mk_find_symbol()
 * 通过二分查找 O(log N) 解析符号名 → 地址。
 */

#pragma once

#include <types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 * 导出符号条目 — 对标 Linux struct kernel_symbol
 * ================================================================ */

typedef struct {
    const char *name;           /**< 符号名字符串（指向 rodata） */
    void       *addr;           /**< 符号的绝对地址 */
} mk_export_sym_t;

/**
 * @brief 导出符号的宏 — 将条目放入 "exportSym" 段
 *
 * @param sym  符号名（不带引号），如 mk_printk
 *
 * 编译后在 rodata 中生成:
 *   { "mk_printk", &mk_printk }
 */
#define MK_EXPORT_SYMBOL(sym) \
    static const mk_export_sym_t __export_##sym \
    __attribute__((used, section("exportSym"))) = { #sym, (void *)&sym }

/* ================================================================
 * 链接脚本提供的 sentinel 符号
 * ================================================================ */

extern const mk_export_sym_t _export_sym_start[];
extern const mk_export_sym_t _export_sym_end[];

/* ================================================================
 * API
 * ================================================================ */

/**
 * @brief 初始化内核符号查找表
 *
 * 将 exportSym 段中的符号条目拷贝到可排序的静态数组中，
 * 按 name 排序后供二分查找使用。
 *
 * 应在 start_kernel 早期调用（kmem 可用之后）。
 */
void mk_export_sym_init(void);

/**
 * @brief 在排序后的符号表中二分查找 — 对标 Linux find_symbol()
 *
 * @param name  符号名字符串
 * @return 找到返回条目指针，否则返回 NULL
 */
const mk_export_sym_t *mk_find_symbol(const char *name);

/**
 * @brief 获取导出符号总数
 */
int mk_export_sym_count(void);

#ifdef __cplusplus
}
#endif
