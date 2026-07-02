#pragma once

#include <types.h>
#include <util.h>
#include <assert.h>
#include <mutex.h>


#define MK_MEM_MAGIC_NUM 0xFEDCBA98 //!< mm的幻数
#define MK_MEM_HEAP_NAME 4      //!< 名字长度

typedef struct mk_mem_heap
{
    char name[MK_MEM_HEAP_NAME];
    struct mk_mem_heap *next;
    struct mk_mem_heap *prev;
    umword_t size; // 可用的大小
    uint32_t used;
    uint32_t magic;
} mk_mem_heap_t;

#define MK_MEM_HEAP_STRUCT_SIZE ALIGN(sizeof(struct mk_mem_heap), 4) //!< 对齐大小

typedef struct mk_mem
{
    struct mk_mem_heap *heap_start; //!< 开始位置
    struct mk_mem_heap *heap_end;   //!< 结束位置
    struct mk_mem_heap *l_heap;     //!< 空闲位置
    mk_mutex_t lock;
} mk_mem_t;

void mk_mem_init(mk_mem_t *_this);
void mk_mem_free(mk_mem_t *_this, void *mem);
void *mk_mem_alloc(mk_mem_t *_this, uint32_t size);

/**
 * @brief 申请内存并设置堆块调试名称
 *
 * @param name  最多 3 个可见字符 + '\0'（4 字节），NULL 表示不设名称
 */
void *mk_mem_alloc_named(mk_mem_t *_this, uint32_t size, const char *name);
int mk_mem_heap_add(mk_mem_t *_this, void *mem, uint32_t size);
void *mk_mem_split(mk_mem_t *_this, void *mem, uint32_t size);
void *mk_mem_alloc_align(mk_mem_t *_this, uint32_t size, uint32_t align);
void *mk_mem_alloc_align_named(mk_mem_t *_this, uint32_t size, uint32_t align,
                                const char *name);
void mk_mem_free_align(mk_mem_t *_this, void *f_mem);
size_t mk_mem_get_free_size(mk_mem_t *_this);
struct mk_mem_heap *mk_mem_get_free(mk_mem_t *_this, struct mk_mem_heap *next,
                              int32_t hope_size, uint32_t *ret_addr);

/**
 * @brief 加锁/解锁内核堆
 *
 * 用于需要跨多个内部函数调用保持原子性的场景（如 MPU 分配）。
 * 调用者必须配对使用，且不要在持锁期间调用公共 mk_mem_* 函数
 * （它们内部也会加锁，导致死锁）。持锁期间应使用 _locked 变体。
 */
void mk_mem_lock(mk_mem_t *_this);
void mk_mem_unlock(mk_mem_t *_this);

/**
 * @brief 遍历空闲块（TOCTOU 安全版，调用者已持锁）
 *
 * 与 mk_mem_get_free_next 相同，但假设锁已被调用者持有，
 * 且额外输出空闲块大小（ret_size），避免调用者在锁外访问 heap->size。
 */
struct mk_mem_heap *mk_mem_get_free_next_locked(mk_mem_t *_this, struct mk_mem_heap *next,
    int32_t hope_size, uint32_t *ret_addr, uint32_t *ret_size,
    struct mk_mem_heap **out_next);

/**
 * @brief 对齐内存分配（调用者已持锁）
 *
 * mk_mem_alloc_align 的核心逻辑，但不执行内部加锁/解锁。
 */
void *mk_mem_alloc_align_locked(mk_mem_t *_this, uint32_t size, uint32_t align,
                                const char *name);

/**
 * @brief 从指定空闲块按偏移量分配（调用者已持锁）
 *
 * 显式指定 data_addr 内的偏移量，分裂块后返回 data_addr + offset。
 * offset=0 时为标准分配（返回 data_addr）。
 */
void *mk_mem_alloc_from_block_offset_locked(mk_mem_t *_this,
                                             uint32_t block_data_addr,
                                             uint32_t size, uint32_t offset);

/**
 * @brief 释放内存（调用者已持锁）
 */
void mem_free_locked(mk_mem_t *_this, void *mem);

/**
 * @brief 统计空闲内存总大小（调用者已持锁）
 */
size_t mk_mem_get_free_size_locked(mk_mem_t *_this);

/**
 * @brief 遍历空闲块（调用者已持锁，旧版 TOCTOU 不安全）
 *
 * @deprecated 推荐使用 mk_mem_get_free_next_locked。
 */
struct mk_mem_heap *mk_mem_get_free_locked(mk_mem_t *_this, struct mk_mem_heap *next,
                                     int32_t hope_size, uint32_t *ret_addr);

/**
 * @brief 遍历并打印堆块信息（调用者已持锁）
 */
void mk_mem_trace_locked(mk_mem_t *_this);

/**
 * @brief 遍历并统计堆块信息（调用者已持锁）
 *
 * @param[out] total  堆总大小
 * @param[out] free   空闲总大小
 */
void mk_mem_info_locked(mk_mem_t *_this, size_t *total, size_t *free);

/**
 * @brief 遍历空闲块（TOCTOU 安全版）
 *
 * 与 mk_mem_get_free 相同，但额外返回下一个 heap 指针（持锁时读取），
 * 避免调用者在锁外访问 heap->next 的 TOCTOU 竞争。
 *
 * @param out_next  输出下一个 heap 指针，供下次迭代使用（调用者无需再访问 ->next）
 */
struct mk_mem_heap *mk_mem_get_free_next(mk_mem_t *_this, struct mk_mem_heap *next,
                                   int32_t hope_size, uint32_t *ret_addr,
                                   struct mk_mem_heap **out_next);

void mk_mem_trace(mk_mem_t *_this);
void mk_mem_info(mk_mem_t *_this, size_t *total, size_t *free);
