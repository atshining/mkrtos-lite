/**
 * @file module.h
 * @brief 内核模块动态加载 — 对标 Linux struct module + module_state
 *
 * 五阶段加载管线:
 *   layout_and_allocate → simplify_symbols → apply_relocations
 *   → complete_formation → do_init_module
 *
 * 状态机: UNFORMED → COMING → LIVE → GOING
 * 引用计数: try_module_get (仅 LIVE) / module_put
 */

#pragma once

#include <types.h>
#include <slist.h>
#include <ref.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ================================================================
 * 常量
 * ================================================================ */

#define MK_MODULE_MAGIC     "MKRMOD."       /**< 模块魔数 */
#define MK_MODULE_NAME_MAX  32              /**< 模块名最大长度 */
#define MK_MODULE_MAX_COUNT CONFIG_MODULE_MAX_COUNT  /**< 最大并发加载数 */

/* ================================================================
 * 模块二进制头部 (放在 .mod 文件开头)
 * ================================================================ */

typedef struct {
    char     magic[8];           /**< "MKRMOD." */
    char     name[MK_MODULE_NAME_MAX];  /**< 模块 ASCII 名 */
    uint32_t version;            /**< 模块版本号 */
    uint32_t text_size;          /**< .text + .rodata 总字节数 (Flash XIP) */
    uint32_t data_size;          /**< .data 总字节数 (含 GOT, 加载到 RAM) */
    uint32_t bss_size;           /**< .bss 总字节数 (RAM, 加载时清零) */
    uint32_t name_table_size;    /**< name_table 总字节数 (count + entries + string_pool) */
    uint32_t text_offset;        /**< text 段在文件中的偏移 (从 header 尾部算) */
    uint32_t data_offset;        /**< data 段在文件中的偏移 (从 header 尾部算) */
    uint32_t got_start;          /**< GOT 起始偏移 (相对 data 段起始) */
    uint32_t got_end;            /**< GOT 结束偏移 (相对 data 段起始) */
    uint32_t rel_start;          /**< .rel 起始偏移 (相对 text 段起始) */
    uint32_t rel_end;            /**< .rel 结束偏移 (相对 text 段起始) */
    uint32_t text_start;         /**< text 段标识值 (用于 GOT/REL 判断引用归属) */
    uint32_t data_start;         /**< data 段标识值 (用于 GOT/REL 判断引用归属) */
    uint32_t init_off;           /**< init(void) 函数偏移 (相对 text 段起始) */
    uint32_t exit_off;           /**< exit(void) 函数偏移 (相对 text 段起始, 0=无) */
    uint32_t reserved[7];        /**< 保留，对齐到 128 字节 (与 module_pack.py 一致) */
} mk_module_header_t;

/* ================================================================
 * Name Table 条目 — 外部符号名→GOT 映射 (打包脚本写入, 加载器使用)
 * ================================================================ */

typedef struct {
    int32_t  got_offset;         /**< 正值=GOT(data), 负值=THM_CALL(text) */
    uint32_t name_offset;        /**< 符号名在 string_pool 中的偏移 */
} mk_mod_name_entry_t;

/* ================================================================
 * 模块状态 — 对标 Linux enum module_state
 * ================================================================ */

enum mk_module_state {
    MK_MOD_STATE_UNFORMED  = 0,  /**< 不存在 */
    MK_MOD_STATE_COMING    = 1,  /**< 加载中, try_module_get 拒绝 */
    MK_MOD_STATE_LIVE      = 2,  /**< 正常运行, 可被引用 */
    MK_MOD_STATE_GOING     = 3,  /**< 卸载中, try_module_get 拒绝 */
};

/* ================================================================
 * 运行时模块结构 — 对标 Linux struct module
 * ================================================================ */

typedef struct mk_module {
    mk_slist_head_t       node;       /**< 全局 mod_list 节点 */
    char                  name[MK_MODULE_NAME_MAX];
    const void           *text_base;  /**< Flash 中的 text 段基址 (XIP) */
    void                 *ram_base;   /**< RAM 中的 data+bss 基址 */
    size_t                ram_size;   /**< data_size + bss_size */
    mk_ref_counter_t      ref;        /**< 引用计数 */
    void                (*exit_fn)(void); /**< exit 函数指针 (text_base + exit_off) */
    enum mk_module_state  state;      /**< 状态机状态 */
} mk_module_t;

/* ================================================================
 * 公开 API
 * ================================================================ */

/**
 * @brief 从 AppFS 加载一个内核模块 — 对标 Linux init_module/finit_module
 *
 * 模块从 /app/<name>.mod 路径读取 (AppFS 扁平文件系统)，完成五阶段加载后 state=LIVE。
 *
 * @param name  模块名 (不含路径前缀和扩展名)
 * @return 0 成功, 负值 errno
 */
int mk_module_load(const char *name);

/**
 * @brief 卸载一个内核模块 — 对标 Linux delete_module
 *
 * 设置 GOING 阻止新引用, 若 ref>1 则返回 -EBUSY。
 * 调用模块 exit 函数, 释放 RAM, 从链表移除。
 *
 * @param name  模块名
 * @return 0 成功, 负值 errno
 */
int mk_module_unload(const char *name);

/**
 * @brief 获取模块引用 — 对标 Linux try_module_get
 *
 * 仅在 state==LIVE 时递增引用计数并返回 true。
 *
 * @param name  模块名
 * @param out   输出模块指针 (成功时写入)
 * @return true 成功获取引用, false 模块不存在或非 LIVE
 */
bool_t mk_module_get(const char *name, mk_module_t **out);

/**
 * @brief 释放模块引用 — 对标 Linux module_put
 *
 * @param mod  由 mk_module_get 返回的模块指针
 */
void mk_module_put(mk_module_t *mod);

/**
 * @brief 遍历所有已加载模块
 *
 * @param cb   回调函数
 * @param arg  透传参数
 */
void mk_module_foreach(void (*cb)(mk_module_t *mod, void *arg), void *arg);

/**
 * @brief 模块子系统初始化 (初始化符号查找表 + mod_list)
 *
 * 应在 start_kernel 早期调用。
 */
void mk_module_init(void);
extern int mk_test_var;

#ifdef __cplusplus
}
#endif
