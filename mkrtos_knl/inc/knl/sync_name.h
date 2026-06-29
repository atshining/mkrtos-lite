/**
 * @file sync_name.h
 * @brief 全局命名同步对象注册表
 *
 * 提供名称→kobject 映射，使得不同 task 可通过名称共享
 * mutex、semaphore、message_queue 等同步对象。
 *
 * 名称空间按类型隔离：同名但不同类型的对象互不冲突。
 */

#pragma once

#include <types.h>
#include <kobject.h>
#include <slist.h>

#define MK_SYNC_NAME_MAX_LEN 32

/**
 * @brief 名称注册表条目
 */
typedef struct mk_sync_name_entry {
    mk_slist_head_t node;          //!< 全局链表节点
    char name[MK_SYNC_NAME_MAX_LEN];
    mk_kobject_t *kobj;            //!< 引用计数的 kobject
    enum mk_knl_obj_type type;     //!< MUTEX / SEMAPHORE / MESSAGE_QUEUE
} mk_sync_name_entry_t;

/**
 * @brief 遍历回调
 *
 * @param name      对象名称
 * @param type      对象类型
 * @param kobj      内核对象指针
 * @param ref_count 当前引用计数
 * @param arg       用户自定义参数
 * @return TRUE 继续遍历，FALSE 提前终止
 */
typedef bool_t (*mk_sync_name_foreach_cb)(const char *name, enum mk_knl_obj_type type,
                                       mk_kobject_t *kobj, int ref_count, void *arg);

/* ================================================================
 * API
 * ================================================================ */

/** 初始化名称注册表（启动时由 MK_INIT_KOBJ 自动调用） */
void mk_sync_name_registry_init(void);

/**
 * @brief 注册名称→kobject 映射
 * @param name 对象名称（最多 MK_SYNC_NAME_MAX_LEN-1 字符）
 * @param kobj 内核对象指针（引用计数+1）
 * @param type 对象类型
 * @return 0 成功，-EEXIST 同名同类型已存在，-EINVAL 参数无效，-ENOMEM 内存不足
 */
int mk_sync_name_register(const char *name, mk_kobject_t *kobj, enum mk_knl_obj_type type);

/**
 * @brief 取消注册名称
 * @param name 对象名称
 * @param type 对象类型
 * @return 0 成功，-ENOENT 未找到
 */
int mk_sync_name_unregister(const char *name, enum mk_knl_obj_type type);

/**
 * @brief 按名称+类型查找内核对象
 *
 * 成功时 kobject 引用计数+1，调用者使用完毕后需调用
 * mk_kobject_release_dec_and_check 释放引用。
 *
 * @param name 对象名称
 * @param type 对象类型
 * @return kobject 指针（引用已+1），NULL 表示未找到
 */
mk_kobject_t *mk_sync_name_lookup(const char *name, enum mk_knl_obj_type type);

/**
 * @brief 移除所有指向指定 kobject 的名称条目
 *
 * 在对象被销毁前调用，防止产生悬空命名。
 * 每个移除的条目会递减 kobject 引用计数。
 *
 * @param kobj 内核对象指针
 */
void mk_sync_name_unregister_for_kobj(mk_kobject_t *kobj);

/**
 * @brief 遍历所有命名对象
 * @param cb  回调函数
 * @param arg 用户自定义参数
 */
void mk_sync_name_foreach(mk_sync_name_foreach_cb cb, void *arg);

/**
 * @brief 判断名称注册表是否为空
 * @return TRUE 为空，FALSE 非空
 */
bool_t mk_sync_name_is_empty(void);
