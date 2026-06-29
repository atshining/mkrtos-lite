/**
 * @file shm.h
 * @author ATShining (1358745329@qq.com)
 * @brief POSIX 共享内存内核接口
 *
 * 提供 shm_open/mk_shm_unlink/mk_shm_getptr/mk_shm_getsize 的内核实现。
 * 所有 task 共享同一块预分配内存池，每个 task 在创建时通过 MPU
 * 一次性配置好对该池的读写权限。池内分配使用普通链式分配器。
 *
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 */

#pragma once

#include <types.h>
#include <kobject.h>
#include <sync_name.h>
#include <task.h>

/**
 * @brief 共享内存内核对象
 */
typedef struct mk_shm_object
{
    mk_kobject_t kobj;                        //!< 内核对象（引用计数、类型、生命周期）
    char      name[MK_SYNC_NAME_MAX_LEN];     //!< 名称
    void     *mem;                         //!< 指向共享内存池中的分配块
    size_t    size;                        //!< 实际分配大小（字节）
} mk_shm_object_t;

/* ================================================================
 * 公共 API
 * ================================================================ */

/**
 * @brief 初始化共享内存子系统（启动时由 MK_INIT_KOBJ 自动调用）
 */
void mk_shm_init(void);

/**
 * @brief 获取共享内存池起始地址
 */
void *mk_shm_pool_get_addr(void);

/**
 * @brief 获取共享内存池大小
 */
size_t mk_shm_pool_get_size(void);

/**
 * @brief 按名称创建或打开共享内存
 *
 * 若 name 不存在：从池中分配 size 字节，创建 mk_shm_object_t，通过 sync_name 注册名称。
 * 若 name 已存在：打开已有对象（size 参数忽略）。
 *
 * @param task  当前任务
 * @param name  共享内存名称
 * @param size  若创建新对象，所需大小（字节）
 * @return >=0 handle，<0 负 errno
 */
int mk_shm_open_by_name(mk_task_t *task, const char *name, size_t size);

/**
 * @brief 移除共享内存的名称绑定
 *
 * 取消名称注册。对象在最后一个 handle 关闭时自动释放。
 *
 * @param name  共享内存名称
 * @return 0 成功，<0 负 errno
 */
int mk_shm_unlink(const char *name);

/**
 * @brief 获取共享内存对象的数据指针
 * @param shm  共享内存对象
 * @return 数据指针
 */
static inline void *mk_shm_getptr(mk_shm_object_t *shm)
{
    return shm->mem;
}

/**
 * @brief 获取共享内存对象的实际大小
 * @param shm  共享内存对象
 * @return 实际大小（字节）
 */
static inline size_t mk_shm_getsize(mk_shm_object_t *shm)
{
    return shm->size;
}
