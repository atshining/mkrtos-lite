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

/*
 * mk_mem_alloc_align_locked 重试次数上限。
 *
 * 对齐分配在非对齐路径中可能因 split 失败或空间不足而触发重试，
 * 每次重试增大 alloc_size（至少增加 MK_MEM_HEAP_STRUCT_SIZE）。
 * 正常情况 0~1 次重试即可成功，设上限 5 防止极端碎片化场景下
 * 潜在无限循环（理论极限：约 size / MK_MEM_HEAP_STRUCT_SIZE 次）。
 */
// #define MK_MEM_ALLOC_ALIGN_MAX_RETRY 32

void mk_mem_init(mk_mem_t *_this)
{
    mk_mutex_init(&_this->lock);
    _this->heap_start = NULL;
    _this->heap_end = NULL;
    _this->l_heap = NULL;
}

void mk_mem_lock(mk_mem_t *_this)
{
    mk_mutex_lock(&_this->lock);
}

void mk_mem_unlock(mk_mem_t *_this)
{
    mk_mutex_unlock(&_this->lock);
}

/* 前向声明：_locked 变体供 mk_mem_alloc_align_locked 使用 */
static void *mem_alloc_locked(mk_mem_t *_this, uint32_t size, const char *name);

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
 * @brief 释放内存（调用者已持锁）
 */
void mem_free_locked(mk_mem_t *_this, void *mem)
{
    struct mk_mem_heap *m_mem;

    if (!mem)
    {
        return;
    }
    m_mem = (struct mk_mem_heap *)((ptr_t)mem - MK_MEM_HEAP_STRUCT_SIZE);
    assert(m_mem->magic == MK_MEM_MAGIC_NUM);
    if (!m_mem->used)
    {
        return;
    }
    m_mem->used = 0;
    m_mem->name[0] = '\0';
    mem_merge(_this, m_mem);
}

/**
 * @brief 释放内存
 * @param[in] mem 释放的内存
 */
void mk_mem_free(mk_mem_t *_this, void *mem)
{
    if (!mem)
    {
        return;
    }
    mk_mutex_lock(&_this->lock);
    mem_free_locked(_this, mem);
    mk_mutex_unlock(&_this->lock);
}
/**
 * @brief 划分内存（调用者已持锁）
 */
static void *mem_split_locked(mk_mem_t *_this, void *mem, uint32_t size)
{
    struct mk_mem_heap *t_mem;
    struct mk_mem_heap *r_mem;
    if (!mem)
    {
        return NULL;
    }
    t_mem = (struct mk_mem_heap *)((ptr_t)mem - MK_MEM_HEAP_STRUCT_SIZE);
    if (t_mem->used == 0 || t_mem->size < MK_MEM_HEAP_STRUCT_SIZE ||
        t_mem->size < size || size < MK_MEM_HEAP_STRUCT_SIZE)
    {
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

    return (void *)((ptr_t)r_mem + MK_MEM_HEAP_STRUCT_SIZE);
}

/**
 * @brief 划分内存
 */
void *mk_mem_split(mk_mem_t *_this, void *mem, uint32_t size)
{
    void *result;
    mk_mutex_lock(&_this->lock);
    result = mem_split_locked(_this, mem, size);
    mk_mutex_unlock(&_this->lock);
    return result;
}
/**
 * @brief 对齐内存分配核心逻辑（调用者已持锁）
 *
 * 在持锁状态下原子完成：分配 → 对齐处理（分裂/隐藏指针）。
 * 调用者负责加锁（mk_mem_lock）和解锁（mk_mem_unlock）。
 *
 * 三种分配路径:
 * 1. 对齐路径 (align_ptr == mem): 地址已对齐，尝试将多余空间分裂回收
 * 2. 分裂路径 (prefix_size >= MK_MEM_HEAP_STRUCT_SIZE): 前缀可形成独立空闲块
 * 3. 隐藏指针路径 (0 < prefix_size < MK_MEM_HEAP_STRUCT_SIZE):
 *    在 align_ptr 前 sizeof(size_t) 字节处隐藏原始指针，释放时恢复
 */
void *mk_mem_alloc_align_locked(mk_mem_t *_this, uint32_t size, uint32_t align,
                                const char *name)
{
    void *mem;
    uint32_t alloc_size;
    void *align_ptr;
    uint32_t prefix_size;
    // int retry = 0;

    alloc_size = ALIGN(ALIGN(size + sizeof(size_t), 4), align);

again_alloc:
    mem = mem_alloc_locked(_this, alloc_size, NULL);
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
            void *split_addr = mem_split_locked(_this, mem, ALIGN(size, 4) + MK_MEM_HEAP_STRUCT_SIZE);
            if (split_addr)
            {
                mem_free_locked(_this, split_addr);
            }
            /* split 失败时忽略，原始块仍有足够空间，仅产生内部碎片 */
        }
        {
            struct mk_mem_heap *h = (struct mk_mem_heap *)((char *)mem - MK_MEM_HEAP_STRUCT_SIZE);
            assert(h->size >= size);
            if (name)
            {
                strncpy(h->name, name, MK_MEM_HEAP_NAME - 1);
                h->name[MK_MEM_HEAP_NAME - 1] = '\0';
            }
        }
        return mem;
    }
    else
    {
        prefix_size = (uint32_t)((ptr_t)align_ptr - (ptr_t)mem);

        if (prefix_size >= MK_MEM_HEAP_STRUCT_SIZE)
        {
            void *split_addr = mem_split_locked(_this, mem, prefix_size);
            if (split_addr == NULL)
            {
                mem_free_locked(_this, mem);
                alloc_size = ALIGN(ALIGN(size + prefix_size + MK_MEM_HEAP_STRUCT_SIZE,
                                         4),
                                   align);
                goto again_alloc;
            }
            mem_free_locked(_this, mem);
            if (((struct mk_mem_heap *)(split_addr - MK_MEM_HEAP_STRUCT_SIZE))->size < size)
            {
                alloc_size = ALIGN(ALIGN(size + prefix_size + MK_MEM_HEAP_STRUCT_SIZE,
                                         4),
                                   align);
                mem_free_locked(_this, split_addr);
                goto again_alloc;
            }
            if (name)
            {
                struct mk_mem_heap *h = (struct mk_mem_heap *)(split_addr - MK_MEM_HEAP_STRUCT_SIZE);
                strncpy(h->name, name, MK_MEM_HEAP_NAME - 1);
                h->name[MK_MEM_HEAP_NAME - 1] = '\0';
            }
            return split_addr;
        }

        /*
         * 前缀太小无法分裂 — 隐藏指针方案。
         * 原始块地址记录在 align_ptr 前的 sizeof(size_t) 字节中。
         * 需要在原始块头上设置 name。
         */
        if (alloc_size - prefix_size < size)
        {
            mem_free_locked(_this, mem);
            alloc_size = ALIGN(ALIGN(size + prefix_size + MK_MEM_HEAP_STRUCT_SIZE,
                                     4),
                               align);
            goto again_alloc;
        }
        assert(prefix_size >= sizeof(size_t));
        *(((size_t *)(align_ptr)) - 1) = (size_t)mem;
        if (name)
        {
            struct mk_mem_heap *h = (struct mk_mem_heap *)((char *)mem - MK_MEM_HEAP_STRUCT_SIZE);
            strncpy(h->name, name, MK_MEM_HEAP_NAME - 1);
            h->name[MK_MEM_HEAP_NAME - 1] = '\0';
        }
        return align_ptr;
    }
}

/**
 * @brief 从指定空闲块按偏移量分配（调用者已持锁）
 *
 * 显式指定 data_addr 内的偏移量，分裂块为 [前缀:free] [后缀:used]，
 * 返回 data_addr + offset。用于 MPU 扫描中的 offset 步进：
 * 当 ALIGN(data_addr, align) 恒等于 data_addr 时，通过显式 offset
 * 生成不同的 predict_addr，避免位置退化。
 *
 * @param[in] _this           内存管理结构
 * @param[in] block_data_addr 目标空闲块的数据区起始地址
 * @param[in] size            请求字节数
 * @param[in] offset          从 data_addr 起的偏移（0 或 ≥ MK_MEM_HEAP_STRUCT_SIZE）
 * @return data_addr + offset，失败返回 NULL
 */
void *mk_mem_alloc_from_block_offset_locked(mk_mem_t *_this,
                                             uint32_t block_data_addr,
                                             uint32_t size, uint32_t offset)
{
    struct mk_mem_heap *heap;
    void *mem;
    uint32_t min_size;

    min_size = ALIGN(size + sizeof(size_t), 4);

    heap = (struct mk_mem_heap *)(block_data_addr - MK_MEM_HEAP_STRUCT_SIZE);
    mem  = (void *)block_data_addr;

    if (heap->magic != MK_MEM_MAGIC_NUM || heap->used)
    {
        return NULL;
    }

    if (offset == 0)
    {
        /* offset = 0: 标准分配（无对齐），返回 data_addr */
        if (heap->size < min_size)
        {
            return NULL;
        }
        heap->used = 1;

        /* 可选：切分尾部多余空间 */
        if (heap->size - min_size > MK_MEM_HEAP_STRUCT_SIZE)
        {
            struct mk_mem_heap *r = (struct mk_mem_heap *)((ptr_t)heap
                + MK_MEM_HEAP_STRUCT_SIZE + min_size);
            r->next  = heap->next;
            r->prev  = heap;
            r->used  = 0;
            r->magic = MK_MEM_MAGIC_NUM;
            r->size  = heap->size - min_size - MK_MEM_HEAP_STRUCT_SIZE;
            r->name[0] = '\0';
            heap->size = min_size;
            heap->next->prev = r;
            heap->next = r;
            if ((ptr_t)_this->l_heap >= (ptr_t)heap)
            {
                _this->l_heap = r;
            }
        }
        else
        {
            if ((ptr_t)_this->l_heap >= (ptr_t)heap)
            {
                _this->l_heap = heap->next;
            }
        }

        strncpy(heap->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
        heap->name[MK_MEM_HEAP_NAME - 1] = '\0';
        assert(heap->size >= size);
        return mem;
    }

    /* offset > 0: 先标记已用，再切分前缀，最后释放前缀 */
    if (offset < MK_MEM_HEAP_STRUCT_SIZE ||
        heap->size < offset + min_size)
    {
        return NULL;
    }

    /*
     * 标记已用（mem_split_locked 要求 used=1）。
     * 暂不更新 l_heap — 后续 mem_free_locked(前缀) 会处理。
     */
    heap->used = 1;
    strncpy(heap->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
    heap->name[MK_MEM_HEAP_NAME - 1] = '\0';

    /*
     * mem_split_locked(mem, offset) 在 mem + offset 处切分:
     *   左块: user data = [mem, mem+offset-MK_MEM_HEAP_STRUCT_SIZE) → 随后释放
     *   右块 (split_addr): user data 从 mem+offset 开始 → 返回给用户
     */
    {
        void *split_addr;
        struct mk_mem_heap *right;

        split_addr = mem_split_locked(_this, mem, offset);
        if (split_addr == NULL)
        {
            /* split 失败，整体释放（回退 mark-used） */
            mem_free_locked(_this, mem);
            return NULL;
        }

        /* 释放前缀（mem_merge 会更新 l_heap） */
        mem_free_locked(_this, mem);

        right = (struct mk_mem_heap *)(split_addr - MK_MEM_HEAP_STRUCT_SIZE);
        if (right->size < size)
        {
            mem_free_locked(_this, split_addr);
            return NULL;
        }

        /* 可选：从后缀切分尾部多余空间 */
        if (right->size - min_size > MK_MEM_HEAP_STRUCT_SIZE)
        {
            void *tail = mem_split_locked(_this, split_addr,
                            min_size + MK_MEM_HEAP_STRUCT_SIZE);
            if (tail)
            {
                mem_free_locked(_this, tail);
            }
        }

        return split_addr;
    }
}

/**
 * @brief 申请一块对齐内存
 *
 * 公共包装：加锁 → 分配 → 解锁。
 */
void *mk_mem_alloc_align(mk_mem_t *_this, uint32_t size, uint32_t align)
{
    void *result;
    mk_mutex_lock(&_this->lock);
    result = mk_mem_alloc_align_locked(_this, size, align, NULL);
    mk_mutex_unlock(&_this->lock);
    return result;
}

void *mk_mem_alloc_align_named(mk_mem_t *_this, uint32_t size, uint32_t align,
                                const char *name)
{
    void *result;
    mk_mutex_lock(&_this->lock);
    result = mk_mem_alloc_align_locked(_this, size, align, name);
    mk_mutex_unlock(&_this->lock);
    return result;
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
 * @brief 申请内存（调用者已持锁）
 * @param[in] size 申请的大小（须已 4 字节对齐）
 */
static void *mem_alloc_locked(mk_mem_t *_this, uint32_t size, const char *name)
{
    struct mk_mem_heap *mem;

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

                mem->size = size;
                mem->used = 1;
                mem->next->prev = mem_temp;
                mem->next = mem_temp;

                _this->l_heap = mem_temp;

                if (name)
                {
                    strncpy(mem->name, name, MK_MEM_HEAP_NAME - 1);
                    mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
                }
                else
                {
                    strncpy(mem->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
                    mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
                }
                return (void *)((ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE);
            }
            else
            {
                mem->used = 1;
                _this->l_heap = mem->next;

                if (name)
                {
                    strncpy(mem->name, name, MK_MEM_HEAP_NAME - 1);
                    mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
                }
                else
                {
                    strncpy(mem->name, mk_task_get_current_name(), MK_MEM_HEAP_NAME - 1);
                    mem->name[MK_MEM_HEAP_NAME - 1] = '\0';
                }
                return (void *)((ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE);
            }
        }
    }
    return NULL;
}

/**
 * @brief 申请内存
 * @param[in] size 申请的大小
 */
void *mk_mem_alloc(mk_mem_t *_this, uint32_t size)
{
    void *result;
    size = ALIGN(size, 4);
    mk_mutex_lock(&_this->lock);
    result = mem_alloc_locked(_this, size, NULL);
    mk_mutex_unlock(&_this->lock);
    return result;
}

void *mk_mem_alloc_named(mk_mem_t *_this, uint32_t size, const char *name)
{
    void *result;
    size = ALIGN(size, 4);
    mk_mutex_lock(&_this->lock);
    result = mem_alloc_locked(_this, size, name);
    mk_mutex_unlock(&_this->lock);
    return result;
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

    mk_printk_direct("total mem size:%d.\n", size);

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
/**
 * @brief 统计空闲内存总大小（调用者已持锁）
 */
size_t mk_mem_get_free_size_locked(mk_mem_t *_this)
{
    size_t size = 0;
    struct mk_mem_heap *mem;

    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (!mem->used)
        {
            size += mem->size;
        }
    }

    return size;
}

size_t mk_mem_get_free_size(mk_mem_t *_this)
{
    size_t result;
    mk_mutex_lock(&_this->lock);
    result = mk_mem_get_free_size_locked(_this);
    mk_mutex_unlock(&_this->lock);
    return result;
}
/**
 * 获取内存中空余的块
 *
 * @note 此函数返回后锁已释放，调用者拿到的 *ret_addr 可能在
 *       使用前被其他线程分配走（TOCTOU 竞争）。调用者需自行
 *       处理此竞争条件。
 */
/**
 * @brief 遍历空闲块（调用者已持锁，旧版 TOCTOU 不安全接口）
 *
 * @deprecated 推荐使用 mk_mem_get_free_next_locked（额外输出 ret_size
 *             和 out_next，避免 TOCTOU）。此函数仅为兼容保留。
 */
struct mk_mem_heap *mk_mem_get_free_locked(mk_mem_t *_this, struct mk_mem_heap *next,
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

    for (; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (hope_size > 0 && !mem->used && mem->size >= (umword_t)hope_size)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            return mem;
        }
        else if (hope_size < 0 && !mem->used)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            return mem;
        }
    }
    return NULL;
}

/**
 * 获取内存中空余的块（旧版，TOCTOU 不安全）
 *
 * @note 此函数返回后锁已释放，调用者拿到的 *ret_addr 可能在
 *       使用前被其他线程分配走（TOCTOU 竞争）。推荐使用
 *       mk_mem_get_free_next 替代。
 */
struct mk_mem_heap *mk_mem_get_free(mk_mem_t *_this, struct mk_mem_heap *next,
                              int hope_size, uint32_t *ret_addr)
{
    struct mk_mem_heap *result;
    mk_mutex_lock(&_this->lock);
    result = mk_mem_get_free_locked(_this, next, hope_size, ret_addr);
    mk_mutex_unlock(&_this->lock);
    return result;
}

/**
 * @brief 遍历空闲块（调用者已持锁）
 *
 * 与 mk_mem_get_free_next 相同，但额外输出:
 * @param ret_size  输出 block->size（持锁时读取，调用者在锁外使用安全）
 */
struct mk_mem_heap *mk_mem_get_free_next_locked(mk_mem_t *_this, struct mk_mem_heap *next,
    int32_t hope_size, uint32_t *ret_addr, uint32_t *ret_size,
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

    for (; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        if (hope_size > 0 && !mem->used && mem->size >= (umword_t)hope_size)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            if (ret_size) *ret_size = (uint32_t)mem->size;
            result = mem;
            break;
        }
        else if (hope_size < 0 && !mem->used)
        {
            *ret_addr = (ptr_t)mem + MK_MEM_HEAP_STRUCT_SIZE;
            if (ret_size) *ret_size = (uint32_t)mem->size;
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

    return result;
}

struct mk_mem_heap *mk_mem_get_free_next(mk_mem_t *_this, struct mk_mem_heap *next,
                                   int32_t hope_size, uint32_t *ret_addr,
                                   struct mk_mem_heap **out_next)
{
    struct mk_mem_heap *result;
    mk_mutex_lock(&_this->lock);
    result = mk_mem_get_free_next_locked(_this, next, hope_size,
                                   ret_addr, NULL, out_next);
    mk_mutex_unlock(&_this->lock);
    return result;
}

/**
 * @brief 遍历并打印堆块信息（调用者已持锁）
 */
void mk_mem_trace_locked(mk_mem_t *_this)
{
    struct mk_mem_heap *mem;
    size_t total = 0;
    size_t free_ = 0;

    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        assert(mem->magic == MK_MEM_MAGIC_NUM);
        mk_printk_direct("%d [0x%x-] %7dB %s\n", mem->used, mem, mem->size, mem->name);
        total += mem->size + MK_MEM_HEAP_STRUCT_SIZE;
        if (mem->used == 0)
        {
            free_ += mem->size;
        }
    }
    mk_printk_direct("mem free size:%d.\n", free_);
    mk_printk_direct("mem total size:%d.\n", total);
}

void mk_mem_trace(mk_mem_t *_this)
{
    mk_printk_direct("================\n");
    mk_printk_direct("start heap:0x%x.\n", _this->heap_start);
    mk_printk_direct("l heap:0x%x.\n", _this->l_heap);
    mk_printk_direct("end heap:0x%x.\n", _this->heap_end);
    mk_mutex_lock(&_this->lock);
    mk_mem_trace_locked(_this);
    mk_mutex_unlock(&_this->lock);
    mk_printk_direct("================\n");
}

/**
 * @brief 遍历并统计堆块信息（调用者已持锁）
 *
 * @param[out] total  堆总大小
 * @param[out] free   空闲总大小
 */
void mk_mem_info_locked(mk_mem_t *_this, size_t *total, size_t *free)
{
    struct mk_mem_heap *mem;
    size_t total_ = 0;
    size_t free_ = 0;

    for (mem = _this->heap_start; mem != _this->heap_end; mem = mem->next)
    {
        mk_printk_direct("%d [0x%x-] %7dB %s\n", mem->used, mem, mem->size, mem->name);
        total_ += mem->size + MK_MEM_HEAP_STRUCT_SIZE;
        if (mem->used == 0)
        {
            free_ += mem->size;
        }
    }
    *total = total_;
    *free = free_;
}

void mk_mem_info(mk_mem_t *_this, size_t *total, size_t *free)
{
    assert(total);
    assert(free);
    mk_printk_direct("================\n");
    mk_printk_direct("start heap:0x%x.\n", _this->heap_start);
    mk_printk_direct("l heap:0x%x.\n", _this->l_heap);
    mk_printk_direct("end heap:0x%x.\n", _this->heap_end);
    mk_mutex_lock(&_this->lock);
    mk_mem_info_locked(_this, total, free);
    mk_mutex_unlock(&_this->lock);
    mk_printk_direct("================\n");
}
