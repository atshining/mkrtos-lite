/**
 * @file shm.c
 * @author ATShining (1358745329@qq.com)
 * @brief POSIX 共享内存内核实现
 *
 * 全局预分配一块共享内存池，所有 task 在创建时通过 MPU 统一配置访问权限。
 * shm_open 从池中分配指定大小的内存块并命名，
 * mk_shm_unlink 移除名称，对象在最后一个 handle 关闭时自动释放。
 *
 * @version 0.1
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 */

#include <shm.h>
#include <kmem.h>
#include <mm_chain.h>
#include <string.h>
#include <err.h>
#include <auto_call.h>
#include <printk.h>
#include <util.h>

/* ================================================================
 * 全局共享内存池
 * ================================================================ */

static uint8_t *shm_pool_addr;   /* 池起始地址 */
static size_t   shm_pool_size;   /* 池大小 */
static mk_mem_t    shm_pool_mem;    /* 池的链式分配器 */

/* ================================================================
 * 公共查询接口
 * ================================================================ */

void *mk_shm_pool_get_addr(void)
{
    return shm_pool_addr;
}

size_t mk_shm_pool_get_size(void)
{
    return shm_pool_size;
}

/* ================================================================
 * 初始化
 * ================================================================ */

/**
 * @brief 初始化共享内存子系统（启动时由 MK_INIT_KOBJ 自动调用）
 */
void mk_shm_init(void)
{
#if CONFIG_SHM_POOL_SIZE > 0
    size_t pool_sz = (size_t)CONFIG_SHM_POOL_SIZE;

    /* 确保池大小是 2 的幂次（整个池要做 MPU 保护，对齐可减少 region 消耗） */
    if (!is_power_of_2((umword_t)pool_sz))
    {
        mk_printk("shm: CONFIG_SHM_POOL_SIZE=%lu is not power of 2, "
               "rounding up\n", (unsigned long)pool_sz);
        pool_sz = (size_t)align_power_of_2((umword_t)pool_sz);
    }

    /* 从内核堆分配池内存，对齐到池大小（MPU 要求） */
    shm_pool_addr = mk_kmem_alloc_align(pool_sz, pool_sz);
    if (!shm_pool_addr)
    {
        mk_printk("shm: pool alloc failed (size=%lu), shm disabled\n",
               (unsigned long)pool_sz);
        shm_pool_size = 0;
        return;
    }

    shm_pool_size = pool_sz;
    mk_mem_init(&shm_pool_mem);
    mk_mem_heap_add(&shm_pool_mem, shm_pool_addr, shm_pool_size);

    mk_printk("shm: pool init OK, addr=0x%lx size=%lu\n",
           (unsigned long)shm_pool_addr, (unsigned long)shm_pool_size);
#else
    shm_pool_addr = NULL;
    shm_pool_size = 0;
#endif
}
MK_INIT_KOBJ(mk_shm_init);

/* ================================================================
 * kobject release 回调
 * ================================================================ */

/**
 * @brief 当最后一个引用释放时，归还内存到池并释放 mk_shm_object_t
 */
static bool_t shm_release(mk_kobject_t *kobj)
{
    mk_shm_object_t *shm = container_of(kobj, mk_shm_object_t, kobj);

    /* 归还内存到池 */
    mk_mem_free(&shm_pool_mem, shm->mem);

    /* 释放 mk_shm_object_t */
    mk_kmem_free(shm);

    return FALSE;
}

/* ================================================================
 * mk_shm_open_by_name — 按名称创建或打开共享内存
 * ================================================================ */

/**
 * @brief 按名称创建或打开共享内存
 *
 * @param task  当前任务
 * @param name  共享内存名称
 * @param size  若创建新对象，所需大小（字节）；若打开已存在对象，忽略
 * @return >=0 handle，<0 负 errno
 */
int mk_shm_open_by_name(mk_task_t *task, const char *name, size_t size)
{
    mk_shm_object_t *shm;
    mk_kobject_t *kobj;
    int handle;
    bool_t existed = FALSE;

    if (!name)
        return -EINVAL;

    if (!shm_pool_addr)
        return -ENOTSUP;  /* shm 未初始化 */

#if CONFIG_SHM_POOL_SIZE > 0
    if (!task->mem.shm_pool_mapped)
        return -ENOMEM;   /* 此 task 未映射 shm 池 */
#endif

    /* 先查找是否已存在 */
    kobj = mk_sync_name_lookup(name, MK_SHM_KOBJ_TYPE);
    if (kobj)
    {
        existed = TRUE;
        shm = container_of(kobj, mk_shm_object_t, kobj);
        /* size 参数忽略，使用已存在对象的大小 */
    }
    else
    {
        /* 创建新对象：size==0 视为纯打开模式，对象不存在返回 -ENOENT */
        if (size == 0)
            return -ENOENT;

        if (size > shm_pool_size)
            return -ENOMEM;

        /* 从池中分配共享内存 */
        void *mem = mk_mem_alloc(&shm_pool_mem, (uint32_t)size);
        if (!mem)
            return -ENOMEM;

        /* 创建 mk_shm_object_t */
        shm = mk_kmem_alloc_named(sizeof(mk_shm_object_t), "shm");
        if (!shm)
        {
            mk_mem_free(&shm_pool_mem, mem);
            return -ENOMEM;
        }

        mk_kobject_init(&shm->kobj, MK_SHM_KOBJ_TYPE);
        shm->kobj.release = shm_release;
        mk_kobject_set_name(&shm->kobj, "shm");
        shm->mem = mem;
        shm->size = size;

        /* 安全复制名称 */
        {
            size_t name_len = strlen(name);
            if (name_len >= MK_SYNC_NAME_MAX_LEN)
                name_len = MK_SYNC_NAME_MAX_LEN - 1;
            memcpy(shm->name, name, name_len);
            shm->name[name_len] = '\0';
        }

        /*
         * 不调用 mk_kobject_list_add: shm 对象通过 sync_name + task handle
         * 双重引用计数管理生命周期。mk_shm_unlink + shm_close 全部释放后
         * refcount 归零自动触发 shm_release 归还池内存。
         */

        /* 注册名称（refcount: 0 → 1） */
        int ret = mk_sync_name_register(name, &shm->kobj, MK_SHM_KOBJ_TYPE);
        if (ret < 0)
        {
            /* 名称注册失败，refcount=0，直接释放 */
            mk_mem_free(&shm_pool_mem, mem);
            mk_kmem_free(shm);
            return ret;
        }

        kobj = &shm->kobj;
    }

    /* 分配 task handle */
    handle = mk_task_sync_alloc(task, kobj);
    if (handle < 0)
    {
        if (!existed)
        {
            /* 新创建的对象：回滚名称注册（refcount: 1 → 0 → shm_release） */
            mk_sync_name_unregister_for_kobj(kobj);
        }
        else
        {
            /* 已存在的对象：释放 lookup 引用 */
            mk_kobject_release_dec_and_check(kobj);
        }
        return handle;
    }

    /*
     * 释放 mk_sync_name_lookup 获取的 lookup 引用（已存在时）。
     * 新创建时不存在 lookup 引用，kobj 直接指向 shm->kobj。
     */
    if (existed)
        mk_kobject_release_dec_and_check(kobj);

    return handle;
}

/* ================================================================
 * mk_shm_unlink — 移除名称绑定
 * ================================================================ */

/**
 * @brief 移除共享内存的名称绑定
 *
 * 取消名称注册。对象本身在最后一个 handle 关闭时自动释放。
 *
 * @param name  共享内存名称
 * @return 0 成功，<0 负 errno
 */
int mk_shm_unlink(const char *name)
{
    mk_kobject_t *kobj;
    mk_task_t *task;
    int i;

    if (!name)
        return -EINVAL;

    task = mk_task_get_current();

    /* 查找名称对应的 kobject */
    kobj = mk_sync_name_lookup(name, MK_SHM_KOBJ_TYPE);
    if (!kobj)
        return -ENOENT;

    /*
     * 释放当前 task 中指向该 kobject 的所有 handle。
     * 同一 task 可通过多次 shm_open 持有多份引用。
     */
    for (i = 0; i < MK_TASK_SYNC_MAX; i++)
    {
        if (task->sync_table[i] == kobj)
        {
            mk_task_sync_free(task, i);
        }
    }

    /* 释放 mk_sync_name_lookup 获取的引用 */
    mk_kobject_release_dec_and_check(kobj);

    /* 取消名称注册（name ref → 0 时触发 shm_release） */
    return mk_sync_name_unregister(name, MK_SHM_KOBJ_TYPE);
}

#include <export_sym.h>
MK_EXPORT_SYMBOL(mk_shm_open_by_name);
MK_EXPORT_SYMBOL(mk_shm_unlink);
MK_EXPORT_SYMBOL(mk_shm_pool_get_addr);
MK_EXPORT_SYMBOL(mk_shm_pool_get_size);
