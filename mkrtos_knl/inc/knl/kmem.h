#pragma once

#include <stdint.h>
#include <types.h>
#include <mm_chain.h>

void mk_kmem_init(void);
void *mk_kmem_alloc(size_t size);
void mk_kmem_free(void *mem);
void *mk_kmem_alloc_align(size_t size, size_t align);
void mk_kmem_free_align(void *mem);

/**
 * @brief 遍历默认内存节点的空闲块（迭代器）
 *
 * 封装 mk_mem_get_free(&mem_manage[0], ...)，供 MPU 分配器等组件
 * 扫描空闲块布局。
 *
 * @param next      上次返回的 heap 指针（NULL 表示从头开始），
 *                  继续迭代时传 heap->next
 * @param hope_size 期望的最小空闲大小（>0 过滤，<0 返回任意空闲块）
 * @param ret_addr  输出可用数据区起始地址
 * @return 找到的空闲块指针，无更多空闲块返回 NULL
 */
struct mk_mem_heap *mk_kmem_get_free(struct mk_mem_heap *next,
                               int32_t hope_size, uint32_t *ret_addr);

/**
 * @brief 遍历默认内存节点的空闲块（带 next 指针的迭代器，TOCTOU 安全）
 *
 * 与 mk_kmem_get_free 功能相同，但额外通过 out_next 返回链表中下一个
 * 堆块的指针。out_next 在持锁时读取，避免调用者自行访问 heap->next
 * 时可能遇到的 TOCTOU 竞争。
 *
 * @param next      上次迭代返回的 out_next（NULL 表示从头开始）
 * @param hope_size 期望的最小空闲大小（>0 过滤，<0 返回任意空闲块）
 * @param ret_addr  输出可用数据区起始地址
 * @param out_next  输出下一个 heap 指针（供下次迭代使用）
 * @return 找到的空闲块指针，无更多空闲块返回 NULL
 */
struct mk_mem_heap *mk_kmem_get_free_next(struct mk_mem_heap *next,
                                    int32_t hope_size, uint32_t *ret_addr,
                                    struct mk_mem_heap **out_next);

/**
 * @brief 加锁/解锁默认内核堆（mem_manage[0]）
 *
 * 用于跨多次内部函数调用保持原子性的场景（如 MPU 分配中的
 * 扫描-分配-验证三段式）。持锁期间必须使用 _locked 变体，
 * 不可调用 mk_kmem_alloc / mk_kmem_free 等公共函数（会死锁）。
 */
void mk_kmem_lock(void);
void mk_kmem_unlock(void);

/**
 * @brief 遍历默认内存节点的空闲块（调用者已持锁，带 size 输出）
 *
 * 与 mk_kmem_get_free_next 功能相同，但额外输出 block->size，
 * 避免调用者在锁外访问 heap->size。
 */
struct mk_mem_heap *mk_kmem_get_free_next_locked(struct mk_mem_heap *next,
    int32_t hope_size, uint32_t *ret_addr, uint32_t *ret_size,
    struct mk_mem_heap **out_next);

/**
 * @brief 对齐内存分配（调用者已持锁）
 *
 * 在 mk_kmem_lock / mk_kmem_unlock 之间使用。
 */
void *mk_kmem_alloc_align_locked(size_t size, size_t align);

/**
 * @brief 从指定空闲块按偏移量分配（调用者已持锁）
 */
void *mk_kmem_alloc_from_block_offset_locked(uint32_t block_data_addr,
                                              size_t size, uint32_t offset);

/**
 * @brief 统计默认堆空闲内存总大小（调用者已持锁）
 */
size_t mk_kmem_get_free_size_locked(void);

/**
 * @brief 遍历默认堆并打印块信息（调用者已持锁）
 */
void mk_kmem_trace_locked(void);

void mk_kmem_trace(void);
size_t mk_kmem_get_free_size(void);

/**
 * @brief 申请内存并设置调试名称（写入堆块头 name 字段）
 *
 * @param name  最多 3 个可见字符 + '\0'（4 字节），NULL 则不设名称
 *              泄漏诊断时 mk_kmem_info 输出此字段定位来源
 */
void *mk_kmem_alloc_named(size_t size, const char *name);

/**
 * @brief 对齐内存分配并设置调试名称
 */
void *mk_kmem_alloc_align_named(size_t size, size_t align, const char *name);

/**
 * @brief 遍历默认堆所有块，打印详情并统计 total/free
 *
 * 输出格式（每块一行）:
 *   used_flag [address-] size name
 *   0 = 空闲, 1 = 在用
 *
 * name 字段揭示分配者（4 字节），用于定位泄漏来源：
 *   "mtx"=mutex, "sem"=semaphore, "mq."=message_queue,
 *   "cv."=condvar, "rw."=rwlock, "tmr"=posix_timer,
 *   "tsk"=task, "th."=thread, "shm"=shared_memory,
 *   "wkq"=workqueue, "vfs"=vfs_file 等
 *
 * @param[out] total  堆总可用大小（含 heap 头开销）
 * @param[out] free   空闲总大小
 */
void mk_kmem_info(size_t *total, size_t *free);
