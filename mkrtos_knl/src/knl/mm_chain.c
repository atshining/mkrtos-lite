/**
 * @file mm.c
 * @author ATShining (1358745329@qq.com)
 * @brief
 * @version 0.1
 * @date 2023-09-29
 *
 * @copyright Copyright (c) 2023
 *
 */
#include <mm_chain.h>
#include <mutex.h>
#include <thread.h>
#include <string.h>
#include <task.h>

/*
 * mk_mem_alloc_align / mk_mem_free_align 的隐藏指针方案将原始块指针
 * 存储在 align_ptr - sizeof(size_t) 处。这要求非零 prefix_size
 * 必须 >= sizeof(size_t)。在 32 位平台上 sizeof(size_t)=4，
 * 且 mk_mem_alloc 返回 4 字节对齐、align 为 2 的幂，非零 prefix_size
 * 最小为 4，该假设始终成立。
 *
 * 若编译以下断言失败，说明当前平台 sizeof(size_t) != 4，
 * 隐藏指针方案需重新设计。
 */
_Static_assert(sizeof(size_t) == 4,
               "mk_mem_alloc_align hidden pointer scheme requires sizeof(size_t) == 4");

void mk_mem_init(mk_mem_t *_this)
{
    mk_mutex_init(&_this->lock);
    _this->heap_start = NULL;
    _this->heap_end = NULL;
    _this->l_heap = NULL;
}
/**
 * @brief 合并空闲的内存
 * @param[in] mem从某一块内存开始内存
 */
static void mem_merge(mk_mem_t *_this, struct mk_mem_heap *mem)
{
    struct mk_mem_heap *prev_mem;
    struct mk_mem_heap *next_mem;
    struct mk_mem_heap *t_mem = mem;

    if (mem->used != 0)
    {
        return;
    }

    prev_mem = t_mem->prev;

    while (prev_mem && prev_mem->used == 0 && ((char *)prev_mem + prev_mem->size + MK_MEM_HEAP_STRUCT_SIZE) == (char *)t_mem)
    {
        prev_mem->size += t_mem->size + MK_MEM_HEAP_STRUCT_SIZE;
        prev_mem->next = t_mem->next;
        t_mem->next->prev = prev_mem;
        t_mem = prev_mem;
        prev_mem = t_mem->prev;
    }
    /* 合并后更新 l_heap，防止其指向已被吸收的块 */
    if (!_this->l_heap || _this->l_heap->used ||
        (ptr_t)t_mem <= (ptr_t)_this->l_heap)
    {
        _this->l_heap = t_mem;
    }

    while (t_mem && t_mem != _this->heap_end && t_mem->used == 0)
    {
        next_mem = t_mem->next;

        if (next_mem == _this->heap_end)
        {
            break;
        }
        if (next_mem->used == 0 && ((char *)t_mem + t_mem->size + MK_MEM_HEAP_STRUCT_SIZE) == (char *)next_mem)
        {
            t_mem->size += next_mem->size + MK_MEM_HEAP_STRUCT_SIZE;
            t_mem->next = next_mem->next;
            next_mem->next->prev = t_mem;
        }
        else
        {
            break;
        }
        /* 不移动 t_mem，继续用合并后的块检查是否还能与下一个合并 */
    }
}
/**
 * @brief 释放内存
 * @param[in] mem 释放的内存
 */
void mk_mem_free(mk_mem_t *_this, void *mem)
{
    struct mk_mem_heap *m_mem;

    if (!mem)
    {
        return;
    }
    mk_mutex_lock(&_this->lock);
    m_mem = (struct mk_mem_heap *)((ptr_t)mem - MK_MEM_HEAP_STRUCT_SIZE);
    assert(m_mem->magic == MK_MEM_MAGIC_NUM);
    if (!m_mem->used)
    {
        mk_mutex_unlock(&_this->lock);
        return;
    }
    m_mem->used = 0;
    m_mem->name[0] = '\0';
    mem_merge(_this, m_mem);
    mk_mutex_unlock(&_this->lock);
}
/**
 * @brief 划分内存
 */
void *mk_mem_split(mk_mem_t *_this, void *mem, uint32_t size)
{
    struct mk_mem_heap *t_mem;
    struct mk_mem_heap *r_mem;
    if (!mem)
    {
        return NULL;
    }
    mk_mutex_lock(&_this->lock);
    t_mem = (struct mk_mem_heap *)((ptr_t)mem - MK_MEM_HEAP_STRUCT_SIZE);
    if (t_mem->used == 0 || t_mem->size < MK_MEM_HEAP_STRUCT_SIZE ||
        t_mem->size < size || size < MK_MEM_HEAP_STRUCT_SIZE)
    {
        mk_mutex_unlock(&_this->lock);
        return NULL;
    }

    r_mem = (struct mk_mem_heap *)((ptr_t)mem + size - MK_MEM_HEAP_STRUCT_SIZE);
    r_mem->used = 1;
    r_mem->size = t_mem->size - size; // 右边的大小
    r_mem->next = t_mem->next;
    r_mem->prev = t_mem;
    r_mem->magic = MK_MEM_MAGIC_NUM;
    strncpy(r_mem->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
    r_mem->name[MK_MEM_HEAP_NAME - 1] = '\0';

    t_mem->next->prev = r_mem;
    t_mem->next = r_mem;
    t_mem->used = 1;
    t_mem->size = size - MK_MEM_HEAP_STRUCT_SIZE;

    strncpy(t_mem->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
    t_mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
    mk_mutex_unlock(&_this->lock);
    // mk_mem_trace(_this);

    return (void *)((ptr_t)r_mem + MK_MEM_HEAP_STRUCT_SIZE);
}
/**
 * @brief申请一块对齐内存
 *
 * 三种分配路径:
 * 1. 对齐路径 (align_ptr == mem): 地址已对齐，尝试将多余空间分裂回收
 * 2. 分裂路径 (prefix_size >= MK_MEM_HEAP_STRUCT_SIZE): 前缀可形成独立空闲块
 * 3. 隐藏指针路径 (0 < prefix_size < MK_MEM_HEAP_STRUCT_SIZE):
 *    在 align_ptr 前 sizeof(size_t) 字节处隐藏原始指针，释放时恢复
 */
void *mk_mem_alloc_align(mk_mem_t *_this, uint32_t size, uint32_t align)
{
    void *mem;
    uint32_t alloc_size;
    void *align_ptr;
    uint32_t prefix_size;

    alloc_size = ALIGN(ALIGN(size + sizeof(size_t), 4), align);
again_alloc:
    mem = mk_mem_alloc(_this, alloc_size);
    if (!mem)
    {
        return NULL;
    }

    align_ptr = (void *)ALIGN((ptr_t)mem, align);
    if (align_ptr == mem)
    {
        /*
         * 已对齐: 如果剩余空间可以形成一个有效空闲块，则分裂回收。
         * 条件: alloc_size >= ALIGN(size, 4) + 2 * MK_MEM_HEAP_STRUCT_SIZE
         * (用户块+块头 + 剩余空闲块至少一个块头大小)
         */
        if (alloc_size >= ALIGN(size, 4) + (MK_MEM_HEAP_STRUCT_SIZE << 1))
        {
            void *split_addr = mk_mem_split(_this, mem, ALIGN(size, 4) + MK_MEM_HEAP_STRUCT_SIZE);
            if (split_addr)
            {
                mk_mem_free(_this, split_addr);
            }
            /* split 失败时忽略，原始块仍有足够空间，仅产生内部碎片 */
        }
        assert(((struct mk_mem_heap *)((char *)mem - MK_MEM_HEAP_STRUCT_SIZE))->size >= size);
        return mem;
    }
    else
    {
        prefix_size = (uint32_t)((ptr_t)align_ptr - (ptr_t)mem);

        /*
         * 前缀够大时可以分裂为独立块:
         *   [left:free] [right:used, 对齐, 返回给用户]
         */
        if (prefix_size >= MK_MEM_HEAP_STRUCT_SIZE)
        {
            void *split_addr = mk_mem_split(_this, mem, prefix_size);
            if (split_addr == NULL)
            {
                mk_mem_free(_this, mem);
                /* 基于已知 prefix_size 重新计算，留足余量避免重试 */
                alloc_size = ALIGN(ALIGN(size + prefix_size + MK_MEM_HEAP_STRUCT_SIZE,
                                         4),
                                   align);
                goto again_alloc;
            }
            mk_mem_free(_this, mem);
            if (((struct mk_mem_heap *)(split_addr - MK_MEM_HEAP_STRUCT_SIZE))->size < size)
            {
                /* 基于已知 prefix_size 重新计算，留足余量避免重试 */
                alloc_size = ALIGN(ALIGN(size + prefix_size + MK_MEM_HEAP_STRUCT_SIZE,
                                         4),
                                   align);
                mk_mem_free(_this, split_addr);
                goto again_alloc;
            }
            return split_addr;
        }

        /*
         * 前缀太小无法分裂 (prefix_size < MK_MEM_HEAP_STRUCT_SIZE)。
         * 通过在对齐地址前 sizeof(size_t) 字节处隐藏原始指针来记录块起始地址。
         *
         * 安全性依赖两个条件（编译期已通过 _Static_assert 验证 sizeof(size_t)==4）:
         * 1. mk_mem_alloc 保证返回 4 字节对齐的地址
         * 2. align 为 2 的幂
         * 由此非零 prefix_size 最小为 4 = sizeof(size_t)，
         * align_ptr - sizeof(size_t) >= mem 始终成立。
         */

        /*
         * 空间检查: alloc_size 是从 mem 开始的总可用空间，减去 prefix_size
         * 后为 align_ptr 处实际可用空间，必须 >= size，否则用户写入会越界。
         */
        if (alloc_size - prefix_size < size)
        {
            mk_mem_free(_this, mem);
            /* 基于已知 prefix_size 重新计算，MK_MEM_HEAP_STRUCT_SIZE 作为安全余量 */
            alloc_size = ALIGN(ALIGN(size + prefix_size + MK_MEM_HEAP_STRUCT_SIZE,
                                     4),
                               align);
            goto again_alloc;
        }
        assert(prefix_size >= sizeof(size_t));
        *(((size_t *)(align_ptr)) - 1) = (size_t)mem;
        return align_ptr;
    }
}
/**
 * @brief 释放申请的对齐内存
 *
 * mk_mem_alloc_align 可能采用两种方式分配:
 * 1. 通过 mk_mem_split 分裂: 块头就在 f_mem - MK_MEM_HEAP_STRUCT_SIZE 处
 * 2. 通过隐藏指针: 块头在对齐地址之前，需要从 f_mem 前的隐藏字段读取
 *
 * 先按方式 1 查找，失败则按方式 2 恢复原始指针再释放。
 */
void mk_mem_free_align(mk_mem_t *_this, void *f_mem)
{
    struct mk_mem_heap *mem;

    mk_mutex_lock(&_this->lock);
    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if ((ptr_t)mem == (ptr_t)f_mem - MK_MEM_HEAP_STRUCT_SIZE)
        {
            break;
        }
    }
    mk_mutex_unlock(&_this->lock);

    if (mem == _this->heap_end)
    {
        /* 未直接找到块头，通过隐藏指针恢复原始地址再释放 */
        void *real_mem = (void *)(*(((size_t *)(f_mem)) - 1));
        mk_mem_free(_this, real_mem);
        return;
    }
    mk_mem_free(_this, f_mem);
}
/**
 * @brief 申请内存
 * @param[in] size 申请的大小
 */
void *mk_mem_alloc(mk_mem_t *_this, uint32_t size)
{

    struct mk_mem_heap *mem;
    size = ALIGN(size, 4);
    mk_mutex_lock(&_this->lock);
    for (mem = _this->l_heap; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (mem->used == 0 && mem->size >= size)
        {
            if (mem->size - size > MK_MEM_HEAP_STRUCT_SIZE)
            {
                struct mk_mem_heap *mem_temp = NULL;
                mem_temp = (struct mk_mem_heap *)((ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE + size);
                mem_temp->next = mem->next;
                mem_temp->prev = mem;
                mem_temp->used = 0;
                mem_temp->magic = MK_MEM_MAGIC_NUM;
                mem_temp->size = mem->size - size - MK_MEM_HEAP_STRUCT_SIZE;
                mem_temp->name[0] = '\0';
                // _this->l_heap = mem_temp;

                mem->size = size;
                mem->used = 1;
                mem->next->prev = mem_temp;
                mem->next = mem_temp;

                _this->l_heap = mem_temp; /* 下次分配从剩余空闲块开始 */

                strncpy(mem->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
                mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
                mk_mutex_unlock(&_this->lock);
                return (void *)((ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE);
            }
            else
            {
                mem->used = 1;
                _this->l_heap = mem->next; /* 下次分配从下一个块开始 */
                strncpy(mem->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
                mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
                mk_mutex_unlock(&_this->lock);
                return (void *)((ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE);
            }
        }
    }
    mk_mutex_unlock(&_this->lock);

    return NULL;
}

int mk_mem_heap_add(mk_mem_t *_this, void *mem, uint32_t size)
{
    if (size < (MK_MEM_HEAP_STRUCT_SIZE << 1))
    {
        return -1;
    }
    {
        ptr_t original_mem = (ptr_t)mem;
        mem = (void *)ALIGN(original_mem, 4);
        size -= (ptr_t)mem - original_mem; /* 减去对齐损失的实际字节 */
    }

    mk_printk("total mem size:%d.\n", size);

    ((struct mk_mem_heap *)mem)->name[0] = '\0';
    ((struct mk_mem_heap *)mem)->used = 0;
    mk_mutex_lock(&_this->lock);
    if (!_this->heap_start)
    {
        _this->heap_start = mem;
        _this->heap_end = (struct mk_mem_heap *)((ptr_t)mem + size - MK_MEM_HEAP_STRUCT_SIZE);
        _this->heap_start->next = _this->heap_end;
        _this->heap_start->prev = NULL;
        _this->heap_start->used = 0;
        _this->heap_start->magic = MK_MEM_MAGIC_NUM;
        _this->heap_start->size = size - (MK_MEM_HEAP_STRUCT_SIZE << 1);
        _this->l_heap = _this->heap_start;

        _this->heap_end->prev = _this->heap_start;
        _this->heap_end->next = NULL;
        _this->heap_end->used = 1;
        _this->heap_end->size = 0;
        _this->heap_end->magic = MK_MEM_MAGIC_NUM;
        _this->heap_end->name[0] = '\0';
    }
    else
    {
        ((struct mk_mem_heap *)mem)->next = _this->heap_start;
        _this->heap_start->prev = ((struct mk_mem_heap *)mem);

        ((struct mk_mem_heap *)mem)->prev = NULL;
        ((struct mk_mem_heap *)mem)->size = size - MK_MEM_HEAP_STRUCT_SIZE;
        ((struct mk_mem_heap *)mem)->magic = MK_MEM_MAGIC_NUM;

        _this->heap_start = mem;
        _this->l_heap = _this->heap_start;
    }
    mk_mutex_unlock(&_this->lock);

    return 0;
}
size_t mk_mem_get_free_size(mk_mem_t *_this)
{
    size_t size = 0;
    struct mk_mem_heap *mem;

    mk_mutex_lock(&_this->lock);
    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (!mem->used)
        {
            size += mem->size;
        }
    }
    mk_mutex_unlock(&_this->lock);

    return size;
}
/**
 * 获取内存中空余的块
 *
 * @note 此函数返回后锁已释放，调用者拿到的 *ret_addr 可能在
 *       使用前被其他线程分配走（TOCTOU 竞争）。调用者需自行
 *       处理此竞争条件。
 */
struct mk_mem_heap *mk_mem_get_free(mk_mem_t *_this, struct mk_mem_heap *next,
                              int hope_size, uint32_t *ret_addr)
{
    struct mk_mem_heap *mem;

    if (!next)
    {
        mem = _this->heap_start;
    }
    else
    {
        mem = next;
    }

    mk_mutex_lock(&_this->lock);
    for (; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (hope_size > 0 && !mem->used && mem->size >= (umword_t)hope_size)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            mk_mutex_unlock(&_this->lock);

            return mem;
        }
        else if (hope_size < 0 && !mem->used)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            mk_mutex_unlock(&_this->lock);

            return mem;
        }
    }
    mk_mutex_unlock(&_this->lock);

    return NULL;
}

struct mk_mem_heap *mk_mem_get_free_next(mk_mem_t *_this, struct mk_mem_heap *next,
                                   int32_t hope_size, uint32_t *ret_addr,
                                   struct mk_mem_heap **out_next)
{
    struct mk_mem_heap *mem;
    struct mk_mem_heap *result = NULL;

    if (!next)
    {
        mem = _this->heap_start;
    }
    else
    {
        mem = next;
    }

    mk_mutex_lock(&_this->lock);
    for (; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (hope_size > 0 && !mem->used && mem->size >= (umword_t)hope_size)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            result = mem;
            break;
        }
        else if (hope_size < 0 && !mem->used)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            result = mem;
            break;
        }
    }

    /* 在持锁状态下安全读取下一个指针 */
    if (out_next)
    {
        if (result)
        {
            *out_next = result->next;
        }
        else
        {
            *out_next = NULL;
        }
    }

    mk_mutex_unlock(&_this->lock);
    return result;
}

void mk_mem_trace(mk_mem_t *_this)
{
    struct mk_mem_heap *mem;
    size_t total = 0;
    size_t free_ = 0;

    mk_printk("================\n");
    mk_printk("start heap:0x%x.\n", _this->heap_start);
    mk_printk("l heap:0x%x.\n", _this->l_heap);
    mk_printk("end heap:0x%x.\n", _this->heap_end);
    mk_mutex_lock(&_this->lock);

    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        mk_printk("%d [0x%x-] %7dB %s\n", mem->used, mem, mem->size, mem->name);
        total += mem->size + MK_MEM_HEAP_STRUCT_SIZE;
        if (mem->used == 0)
        {
            free_ += mem->size;
        }
    }
    mk_mutex_unlock(&_this->lock);
    mk_printk("mem free size:%d.\n", free_);
    mk_printk("mem total size:%d.\n", total);
    mk_printk("================\n");
}
void mk_mem_info(mk_mem_t *_this, size_t *total, size_t *free)
{
    assert(total);
    assert(free);
    struct mk_mem_heap *mem;
    size_t total_ = 0;
    size_t free_ = 0;
    mk_printk("================\n");
    mk_printk("start heap:0x%x.\n", _this->heap_start);
    mk_printk("l heap:0x%x.\n", _this->l_heap);
    mk_printk("end heap:0x%x.\n", _this->heap_end);
    mk_mutex_lock(&_this->lock);

    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        mk_printk("%d [0x%x-] %7dB %s\n", mem->used, mem, mem->size, mem->name);
        total_ += mem->size + MK_MEM_HEAP_STRUCT_SIZE;
        if (mem->used == 0)
        {
            free_ += mem->size;
        }
    }
    mk_mutex_unlock(&_this->lock);
    mk_printk("================\n");
    *total = total_;
    *free = free_;
}
