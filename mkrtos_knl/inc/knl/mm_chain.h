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
int mk_mem_heap_add(mk_mem_t *_this, void *mem, uint32_t size);
void *mk_mem_split(mk_mem_t *_this, void *mem, uint32_t size);
void *mk_mem_alloc_align(mk_mem_t *_this, uint32_t size, uint32_t align);
void mk_mem_free_align(mk_mem_t *_this, void *f_mem);
size_t mk_mem_get_free_size(mk_mem_t *_this);
struct mk_mem_heap *mk_mem_get_free(mk_mem_t *_this, struct mk_mem_heap *next,
                              int32_t hope_size, uint32_t *ret_addr);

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
