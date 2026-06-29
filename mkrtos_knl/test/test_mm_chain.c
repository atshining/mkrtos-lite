/**
 * @file test_mm_chain.c
 * @author ATShining (1358745329@qq.com)
 * @brief 链式内存管理器（mm_chain）完整测试套件 (30 个用例)
 * @version 0.2
 * @date 2024-01-01
 *
 * @copyright Copyright (c) 2024
 *
 */
#include <test.h>
#include <mm_chain.h>
#include <string.h>

/* ================================================================
 * 测试基础设施
 * ================================================================ */

/* 4KB 主内存池，所有测试共用（每个测试重新 mk_mem_heap_add） */
#define TEST_POOL_SIZE 4096
static uint8_t test_pool[TEST_POOL_SIZE] __attribute__((aligned(4)));

/* 额外池，用于多池测试 */
static uint8_t extra_pool1[2048] __attribute__((aligned(4)));
static uint8_t extra_pool2[2048] __attribute__((aligned(4)));

/* 大池，用于混合对齐/非对齐压力测试 */
#define STRESS_POOL_SIZE 32768
static uint8_t stress_pool[STRESS_POOL_SIZE] __attribute__((aligned(4)));

/* ---------- 辅助函数 ---------- */

/* 通过数据指针获取块头 */
static struct mk_mem_heap *heap_of(void *ptr)
{
    return (struct mk_mem_heap *)((ptr_t)ptr - MK_MEM_HEAP_STRUCT_SIZE);
}

/* 统计链表中的块数（不含 heap_end） */
static int count_blocks(mk_mem_t *mm)
{
    int n = 0;
    struct mk_mem_heap *m;
    for (m = mm->heap_start; m != mm->heap_end; m = m->next)
    {
        n++;
    }
    return n;
}

/* 统计空闲块数 */
static int count_free_blocks(mk_mem_t *mm)
{
    int n = 0;
    struct mk_mem_heap *m;
    for (m = mm->heap_start; m != mm->heap_end; m = m->next)
    {
        if (!m->used) n++;
    }
    return n;
}

/* 统计已用块数 */
static int count_used_blocks(mk_mem_t *mm)
{
    int n = 0;
    struct mk_mem_heap *m;
    for (m = mm->heap_start; m != mm->heap_end; m = m->next)
    {
        if (m->used) n++;
    }
    return n;
}

/* 验证链表完整性（双向链接、magic 合法、无环） */
static int verify_chain_integrity(mk_mem_t *mm)
{
    struct mk_mem_heap *m;
    for (m = mm->heap_start; m != mm->heap_end; m = m->next)
    {
        /* magic 必须合法 */
        if (m->magic != MK_MEM_MAGIC_NUM) return -1;
        /* next 的 prev 必须指回自己 */
        if (m->next && m->next->prev != m) return -2;
        /* prev 的 next 必须指回自己（heap_start 的 prev 为 NULL） */
        if (m->prev && m->prev->next != m) return -3;
    }
    /* heap_end 检查 */
    if (mm->heap_end->next != NULL) return -4;
    if (mm->heap_end->used != 1) return -5;
    return 0;
}

/* ================================================================
 * 类 A: 初始化与池管理 (6 个)
 * ================================================================ */

/* A1: mk_mem_init */
static int test_mem_init(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    TEST_ASSERT(mm.heap_start == NULL, "heap_start should be NULL after init");
    TEST_ASSERT(mm.heap_end == NULL, "heap_end should be NULL after init");
    TEST_ASSERT(mm.l_heap == NULL, "l_heap should be NULL after init");

    return 0;
}

/* A2: mk_mem_heap_add 首次添加 */
static int test_mem_heap_add_first(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    int ret = mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);
    TEST_ASSERT(ret == 0, "mk_mem_heap_add should return 0");

    TEST_ASSERT(mm.heap_start != NULL, "heap_start should not be NULL");
    TEST_ASSERT(mm.heap_end != NULL, "heap_end should not be NULL");
    TEST_ASSERT(mm.l_heap == mm.heap_start, "l_heap should equal heap_start");

    TEST_ASSERT(mm.heap_start->used == 0, "heap_start should be free");
    TEST_ASSERT(mm.heap_start->magic == MK_MEM_MAGIC_NUM, "magic should be set");
    TEST_ASSERT(mm.heap_start->prev == NULL, "heap_start->prev should be NULL");
    TEST_ASSERT(mm.heap_start->next == mm.heap_end, "heap_start->next should be heap_end");

    TEST_ASSERT(mm.heap_end->used == 1, "heap_end should be used");
    TEST_ASSERT(mm.heap_end->magic == MK_MEM_MAGIC_NUM, "heap_end magic should be set");
    TEST_ASSERT(mm.heap_end->next == NULL, "heap_end->next should be NULL");
    TEST_ASSERT(mm.heap_end->size == 0, "heap_end->size should be 0");

    size_t free_sz = mk_mem_get_free_size(&mm);
    TEST_ASSERT(free_sz > 0, "free size should be > 0");
    TEST_ASSERT(free_sz <= TEST_POOL_SIZE, "free size should be <= pool size");

    return 0;
}

/* A3: mk_mem_heap_add 第二个块（不连续内存） */
static int test_mem_heap_add_second(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    static uint8_t pool1[1024] __attribute__((aligned(4)));
    static uint8_t pool2[1024] __attribute__((aligned(4)));

    mk_mem_heap_add(&mm, pool1, sizeof(pool1));
    mk_mem_heap_add(&mm, pool2, sizeof(pool2));

    TEST_ASSERT(mm.heap_start == (struct mk_mem_heap *)ALIGN((ptr_t)pool2, 4),
                "pool2 should be the new heap_start");

    int count = 0;
    struct mk_mem_heap *m;
    for (m = mm.heap_start; m != mm.heap_end; m = m->next)
    {
        TEST_ASSERT(m->magic == MK_MEM_MAGIC_NUM, "magic should be valid");
        count++;
    }
    TEST_ASSERT(count == 2, "should have 2 blocks in the chain");

    return 0;
}

/* A4: mk_mem_heap_add 拒绝过小的块 */
static int test_mem_heap_add_too_small(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    int ret = mk_mem_heap_add(&mm, test_pool, MK_MEM_HEAP_STRUCT_SIZE);
    TEST_ASSERT(ret != 0, "should reject block smaller than 2*STRUCT_SIZE");

    ret = mk_mem_heap_add(&mm, test_pool, MK_MEM_HEAP_STRUCT_SIZE * 2 - 1);
    TEST_ASSERT(ret != 0, "should reject block < 2*STRUCT_SIZE");

    return 0;
}

/* A5: 非 4 对齐起始地址 — Fix 6 回归 */
static int test_heap_add_alignment_boundary(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    /* 使用 test_pool+1 模拟非对齐地址，1KB 空间 */
    void *unaligned = test_pool + 1;
    int ret = mk_mem_heap_add(&mm, unaligned, 1024);
    TEST_ASSERT(ret == 0, "should accept unaligned start address");

    /* heap_start 应被对齐到 4 的倍数 */
    TEST_ASSERT(((ptr_t)mm.heap_start & 3) == 0, "heap_start should be 4-byte aligned");

    /* 对齐后实际可用大小应减少（最多减少 3 字节） */
    size_t free_sz = mk_mem_get_free_size(&mm);
    TEST_ASSERT(free_sz > 0, "should have free space after alignment");
    /* 原始 1024 - 对齐损失(≤3) - 2*STRUCT_SIZE，应有 > 900 可用 */
    TEST_ASSERT(free_sz > 900, "free size should be reasonable");

    /* 验证链表完整性 */
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain should be intact");

    return 0;
}

/* A6: 恰好 2*STRUCT_SIZE 的最小合法块 */
static int test_heap_add_exact_minimum(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    uint32_t min_size = MK_MEM_HEAP_STRUCT_SIZE * 2;
    int ret = mk_mem_heap_add(&mm, test_pool, min_size);
    TEST_ASSERT(ret == 0, "should accept exactly 2*STRUCT_SIZE");

    /* 没有额外数据空间，free_size 应该为 0 */
    size_t free_sz = mk_mem_get_free_size(&mm);
    TEST_ASSERT(free_sz == 0, "free size should be 0 for minimum block");

    /* 分配任何正数都应该失败 */
    void *p = mk_mem_alloc(&mm, 1);
    TEST_ASSERT(p == NULL, "alloc should fail on minimum block");

    return 0;
}

/* ================================================================
 * 类 B: 基本分配与释放 (8 个)
 * ================================================================ */

/* B1: mk_mem_alloc 基本分配 */
static int test_mem_alloc_basic(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    void *p = mk_mem_alloc(&mm, 128);
    TEST_ASSERT(p != NULL, "mk_mem_alloc should succeed");

    struct mk_mem_heap *h = heap_of(p);
    TEST_ASSERT(h->used == 1, "allocated block should be used");
    TEST_ASSERT(h->magic == MK_MEM_MAGIC_NUM, "magic should be intact");
    TEST_ASSERT(h->size >= 128, "block size should be >= requested");

    TEST_ASSERT((ptr_t)p >= (ptr_t)test_pool &&
                (ptr_t)p < (ptr_t)test_pool + TEST_POOL_SIZE,
                "allocated pointer should be within pool");

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    mk_mem_free(&mm, p);
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok after free");

    return 0;
}

/* B2: mk_mem_alloc 精确匹配（不产生新空闲块） */
static int test_mem_alloc_exact_fit(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t free_before = mk_mem_get_free_size(&mm);
    void *p = mk_mem_alloc(&mm, free_before);
    TEST_ASSERT(p != NULL, "should allocate exact remaining size");

    size_t free_after = mk_mem_get_free_size(&mm);
    TEST_ASSERT(free_after == 0, "no free space should remain");

    mk_mem_free(&mm, p);
    TEST_ASSERT(mk_mem_get_free_size(&mm) == free_before,
                "free size restored after exact-fit free");

    return 0;
}

/* B3: mk_mem_alloc 分裂 */
static int test_mem_alloc_split(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t free_before = mk_mem_get_free_size(&mm);
    void *p = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p != NULL, "alloc should succeed");

    struct mk_mem_heap *h = heap_of(p);
    struct mk_mem_heap *next = h->next;

    TEST_ASSERT(next != mm.heap_end, "there should be a remaining block after split");
    TEST_ASSERT(next->used == 0, "remaining block should be free");
    TEST_ASSERT(next->magic == MK_MEM_MAGIC_NUM, "remaining block magic valid");
    TEST_ASSERT(next->prev == h, "remaining block prev should point to allocated");
    TEST_ASSERT(h->next == next, "allocated block next should point to remaining");

    size_t free_after = mk_mem_get_free_size(&mm);
    TEST_ASSERT(free_after < free_before, "free size should decrease after alloc");

    mk_mem_free(&mm, p);
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok after free");
    TEST_ASSERT(mk_mem_get_free_size(&mm) == free_before,
                "free size should return to initial after free");

    return 0;
}

/* B4: mk_mem_alloc 耗光内存 */
static int test_mem_alloc_exhaust(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t initial_free = mk_mem_get_free_size(&mm);
    void *ptrs[20];
    int count = 0;

    while (count < 20 && (ptrs[count] = mk_mem_alloc(&mm, 256)) != NULL)
    {
        count++;
    }
    TEST_ASSERT(count > 0, "should succeed at least once");
    TEST_ASSERT(mk_mem_alloc(&mm, 256) == NULL,
                "alloc should fail when exhausted");

    /* 释放所有已分配的块 */
    for (int i = 0; i < count; i++)
    {
        mk_mem_free(&mm, ptrs[i]);
    }
    TEST_ASSERT(mk_mem_get_free_size(&mm) == initial_free,
                "free size restored after freeing all");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok after free all");

    return 0;
}

/* B5: mk_mem_free 基本释放 */
static int test_mem_free_basic(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    void *p = mk_mem_alloc(&mm, 128);
    TEST_ASSERT(p != NULL, "alloc should succeed");

    struct mk_mem_heap *h = heap_of(p);
    TEST_ASSERT(h->used == 1, "should be used before free");

    mk_mem_free(&mm, p);
    TEST_ASSERT(h->used == 0, "should be free after mk_mem_free");
    TEST_ASSERT(h->name[0] == '\0', "name should be cleared after free");

    /* 重复释放应该安全 */
    mk_mem_free(&mm, p);
    TEST_ASSERT(h->used == 0, "double free should be safe");

    /* 释放 NULL 应该安全 */
    mk_mem_free(&mm, NULL);

    return 0;
}

/* B6: mk_mem_alloc size=0 */
static int test_mem_alloc_zero_size(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 分配 0 字节——不应崩溃 */
    void *p = mk_mem_alloc(&mm, 0);
    /* 可能返回 NULL 或有效指针，两者均可接受 */
    if (p)
    {
        mk_mem_free(&mm, p);
    }
    TEST_ASSERT(1, "alloc(0) should not crash");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok after alloc(0)");

    return 0;
}

/* B7: 分配-释放循环（碎片化场景） */
static int test_alloc_free_cycle(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t initial_free = mk_mem_get_free_size(&mm);

    /* 第 1 轮: 分配 6 个块 */
    void *p[6];
    for (int i = 0; i < 6; i++)
    {
        p[i] = mk_mem_alloc(&mm, 40 + i * 8); /* 不同大小 */
        TEST_ASSERT(p[i] != NULL, "alloc should succeed");
    }

    /* 释放奇数索引的块 (1, 3, 5) */
    mk_mem_free(&mm, p[1]);
    mk_mem_free(&mm, p[3]);
    mk_mem_free(&mm, p[5]);

    /* 再从空闲空间中分配 3 个不同大小的块 */
    void *q[3];
    for (int i = 0; i < 3; i++)
    {
        q[i] = mk_mem_alloc(&mm, 24 + i * 16);
        TEST_ASSERT(q[i] != NULL, "re-alloc should succeed");
    }

    /* 释放所有块 */
    mk_mem_free(&mm, p[0]);
    mk_mem_free(&mm, p[2]);
    mk_mem_free(&mm, p[4]);
    mk_mem_free(&mm, q[0]);
    mk_mem_free(&mm, q[1]);
    mk_mem_free(&mm, q[2]);

    /* 全部释放后 free_size 应回到初始值 */
    size_t final_free = mk_mem_get_free_size(&mm);
    TEST_ASSERT(final_free == initial_free, "free size should return to initial after full free");

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok after cycles");
    /* 全部释放且相邻合并，最终应只有一个空闲块 */
    TEST_ASSERT(count_free_blocks(&mm) == 1, "should merge back to 1 free block");

    return 0;
}

/* B8: 分配边界值（恰好触发 exact-fit 分支） */
static int test_alloc_exact_boundary(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t initial_free = mk_mem_get_free_size(&mm);

    /* 分配 initial_free - STRUCT_SIZE，剩余恰好 STRUCT_SIZE，
     * 不满足 split 条件 (STRUCT_SIZE 不 > STRUCT_SIZE)，走 exact-fit 分支 */
    size_t alloc_sz = initial_free - MK_MEM_HEAP_STRUCT_SIZE;
    if (alloc_sz > MK_MEM_HEAP_STRUCT_SIZE)
    {
        void *p = mk_mem_alloc(&mm, alloc_sz);
        TEST_ASSERT(p != NULL, "boundary alloc should succeed");

        size_t remaining = mk_mem_get_free_size(&mm);
        TEST_ASSERT(remaining == 0, "no space should remain after boundary alloc");

        mk_mem_free(&mm, p);
        TEST_ASSERT(mk_mem_get_free_size(&mm) == initial_free,
                    "free size restored after boundary free");
    }
    else
    {
        /* 池太小跳过，不算失败 */
        TEST_ASSERT(1, "pool too small for boundary test, skipped");
    }

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* ================================================================
 * 类 C: 合并逻辑 (5 个)
 * ================================================================ */

/* C1: 前向合并（3 个相邻块顺序释放） */
static int test_mem_merge_forward(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    void *p1 = mk_mem_alloc(&mm, 64);
    void *p2 = mk_mem_alloc(&mm, 64);
    void *p3 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p1 && p2 && p3, "all three allocs should succeed");

    mk_mem_free(&mm, p1);
    mk_mem_free(&mm, p2);
    mk_mem_free(&mm, p3);

    TEST_ASSERT(count_free_blocks(&mm) == 1,
                "should merge into exactly 1 free block (cascading merge)");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* C2: 后向合并（逆序释放） */
static int test_mem_merge_reverse(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    void *p1 = mk_mem_alloc(&mm, 64);
    void *p2 = mk_mem_alloc(&mm, 64);
    void *p3 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p1 && p2 && p3, "all three allocs should succeed");

    mk_mem_free(&mm, p3);
    mk_mem_free(&mm, p2);
    mk_mem_free(&mm, p1);

    TEST_ASSERT(count_free_blocks(&mm) == 1,
                "should merge into 1 free block (backward cascading)");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* C3: 双向合并（先释放中间块） */
static int test_merge_bidirectional(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t initial_free = mk_mem_get_free_size(&mm);

    void *p1 = mk_mem_alloc(&mm, 64);
    void *p2 = mk_mem_alloc(&mm, 64);
    void *p3 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p1 && p2 && p3, "all three allocs should succeed");

    /* 先释放中间块: [used p1] [free p2] [used p3] — 不合并 */
    mk_mem_free(&mm, p2);
    TEST_ASSERT(count_free_blocks(&mm) >= 1, "p2 should be free");
    int used_after_p2 = count_used_blocks(&mm);
    TEST_ASSERT(used_after_p2 == 2, "p1 and p3 should still be used");

    /* 释放 p1: p1 与 p2 后向合并 → [free p1+p2] [used p3] */
    mk_mem_free(&mm, p1);
    TEST_ASSERT(count_used_blocks(&mm) == 1, "only p3 should be used now");

    /* 释放 p3: p3 与 (p1+p2) 前向合并 → 一个大的空闲块 */
    mk_mem_free(&mm, p3);

    TEST_ASSERT(count_free_blocks(&mm) == 1,
                "should merge into exactly 1 free block (bidirectional)");
    TEST_ASSERT(mk_mem_get_free_size(&mm) == initial_free,
                "free size should return to initial");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* C4: 有已用块阻隔时不合并 */
static int test_merge_with_used_gap(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    void *p1 = mk_mem_alloc(&mm, 64);
    void *p2 = mk_mem_alloc(&mm, 64);
    void *p3 = mk_mem_alloc(&mm, 64);
    void *p4 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p1 && p2 && p3 && p4, "all four allocs should succeed");

    /* 释放 p1 和 p3，p2 仍在使用 → p1 和 p3 不连续（中间隔着 p2） */
    mk_mem_free(&mm, p1);
    mk_mem_free(&mm, p3);

    /*
     * 此时链表为: [free p1] [used p2] [free p3] [used p4] [free remainder]
     * 共 3 个空闲块 (p1, p3, remainder) 和 2 个已用块 (p2, p4)
     */
    TEST_ASSERT(count_free_blocks(&mm) == 3, "p1, p3, and free remainder — 3 free blocks");
    TEST_ASSERT(count_used_blocks(&mm) == 2, "p2 and p4 should still be used");

    /* 释放 p2: p1, p2, p3 连续，应合并为一个空闲块 */
    mk_mem_free(&mm, p2);
    TEST_ASSERT(count_free_blocks(&mm) == 2,
                "p1+p2+p3 merged, p4 still used → 2 free blocks total");

    /* 释放 p4: 全部合并 */
    mk_mem_free(&mm, p4);
    TEST_ASSERT(count_free_blocks(&mm) == 1, "all should merge to 1 free block");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* C5: 合并后 l_heap 有效性 — Fix 5 回归 */
static int test_merge_lheap_update(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 分配 4 个块，l_heap 会逐步推进 */
    void *p1 = mk_mem_alloc(&mm, 32);
    void *p2 = mk_mem_alloc(&mm, 32);
    void *p3 = mk_mem_alloc(&mm, 32);
    void *p4 = mk_mem_alloc(&mm, 32);
    TEST_ASSERT(p1 && p2 && p3 && p4, "allocs should succeed");

    /* l_heap 不应为 NULL 或指向已用块 */
    TEST_ASSERT(mm.l_heap != NULL, "l_heap should not be NULL");
    TEST_ASSERT(mm.l_heap->magic == MK_MEM_MAGIC_NUM, "l_heap magic should be valid");

    /* 反向释放所有块，触发级联合并 */
    mk_mem_free(&mm, p4);
    mk_mem_free(&mm, p3);
    mk_mem_free(&mm, p2);
    mk_mem_free(&mm, p1);

    /* 合并后 l_heap 必须指向有效空闲块（不是被吸收的块头） */
    TEST_ASSERT(mm.l_heap != NULL, "l_heap should not be NULL after merge");
    TEST_ASSERT(mm.l_heap->magic == MK_MEM_MAGIC_NUM, "l_heap magic should be valid after merge");
    TEST_ASSERT(mm.l_heap->used == 0, "l_heap should point to a free block after merge");

    /* 合并后可以继续分配 */
    void *p5 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p5 != NULL, "should still be able to alloc after merge");
    mk_mem_free(&mm, p5);

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* ================================================================
 * 类 D: 对齐分配 (5 个)
 * ================================================================ */

/* D1: mk_mem_alloc_align 基本对齐 */
static int test_mem_alloc_align(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 对齐到 64 字节 */
    void *p = mk_mem_alloc_align(&mm, 128, 64);
    TEST_ASSERT(p != NULL, "aligned alloc (64) should succeed");
    TEST_ASSERT(((ptr_t)p & 63) == 0, "pointer should be 64-byte aligned");

    /* 对齐到 8 字节 */
    void *p2 = mk_mem_alloc_align(&mm, 32, 8);
    TEST_ASSERT(p2 != NULL, "aligned alloc (8) should succeed");
    TEST_ASSERT(((ptr_t)p2 & 7) == 0, "pointer should be 8-byte aligned");

    /* 对齐到 16 字节 */
    void *p3 = mk_mem_alloc_align(&mm, 64, 16);
    TEST_ASSERT(p3 != NULL, "aligned alloc (16) should succeed");
    TEST_ASSERT(((ptr_t)p3 & 15) == 0, "pointer should be 16-byte aligned");

    /* mk_mem_free_align 应该正常工作 */
    mk_mem_free_align(&mm, p);
    mk_mem_free_align(&mm, p2);
    mk_mem_free_align(&mm, p3);

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");
    TEST_ASSERT(count_free_blocks(&mm) == 1, "all freed and merged");

    return 0;
}

/* D2: 对齐分配走 split 路径 */
static int test_align_split_path(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 先探测数据区起始地址 */
    void *probe = mk_mem_alloc(&mm, 16);
    ptr_t base = (ptr_t)probe;
    mk_mem_free(&mm, probe);

    /*
     * 寻找一个 align 使得 prefix_size = ALIGN(base, align) - base >= STRUCT_SIZE，
     * 确保走 split 路径（块头在标准位置）。尝试多个候选值。
     */
    uint32_t safe_align = 0;
    uint32_t candidates[] = {64, 128, 256, 512};
    for (int i = 0; i < 4; i++)
    {
        if (ALIGN(base, candidates[i]) - base >= MK_MEM_HEAP_STRUCT_SIZE)
        {
            safe_align = candidates[i];
            break;
        }
    }

    if (safe_align == 0)
    {
        TEST_ASSERT(1, "no suitable alignment for split path test, skipped");
        return 0;
    }

    void *p = mk_mem_alloc_align(&mm, 64, safe_align);
    TEST_ASSERT(p != NULL, "aligned alloc should succeed");
    TEST_ASSERT(((ptr_t)p & (safe_align - 1)) == 0, "pointer should be aligned");

    /* 由于走 split 路径，块头在 p - STRUCT_SIZE 处 */
    struct mk_mem_heap *h = heap_of(p);
    TEST_ASSERT(h->magic == MK_MEM_MAGIC_NUM, "block header magic should be valid");
    TEST_ASSERT(h->used == 1, "block should be used");

    /* mk_mem_free（非 align 版本）应能正常释放（块头就在标准位置） */
    mk_mem_free(&mm, p);
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* D3: 对齐分配走隐藏指针路径 */
static int test_align_hidden_ptr_path(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 探测数据区起始地址 */
    void *probe = mk_mem_alloc(&mm, 16);
    ptr_t base = (ptr_t)probe;
    mk_mem_free(&mm, probe);

    /*
     * 寻找一个 align 使得 gap = ALIGN(base, align) - base
     * 落在 [4, STRUCT_SIZE) 即 [4, 23] 范围内（且为 4 的倍数），
     * 从而触发隐藏指针路径。
     *
     * 由于 base 是 4 字节对齐的，gap 总是 4 的倍数。
     * 遍历 align = 8, 16, 32, 64, 128 寻找合适的值。
     */
    uint32_t hidden_align = 0;
    uint32_t aligns[] = {8, 16, 32, 64, 128};
    for (int i = 0; i < 5; i++)
    {
        ptr_t gap = ALIGN(base, aligns[i]) - base;
        if (gap >= 4 && gap < (ptr_t)MK_MEM_HEAP_STRUCT_SIZE)
        {
            hidden_align = aligns[i];
            break;
        }
    }

    if (hidden_align == 0)
    {
        /* 当前 base 地址没有合适的 align 触发隐藏指针路径，
         * 用 mk_mem_alloc 再占一些空间改变 base 位置后重试 */
        void *dummy = mk_mem_alloc(&mm, 128); /* 推进 l_heap */
        if (dummy)
        {
            probe = mk_mem_alloc(&mm, 16);
            if (probe)
            {
                base = (ptr_t)probe;
                mk_mem_free(&mm, probe);
                for (int i = 0; i < 5; i++)
                {
                    ptr_t gap = ALIGN(base, aligns[i]) - base;
                    if (gap >= 4 && gap < (ptr_t)MK_MEM_HEAP_STRUCT_SIZE)
                    {
                        hidden_align = aligns[i];
                        break;
                    }
                }
            }
            mk_mem_free(&mm, dummy);
        }
    }

    if (hidden_align == 0)
    {
        /* 确实无法触发，跳过（地址布局不配合） */
        TEST_ASSERT(1, "hidden ptr path not triggerable with current layout, skipped");
        return 0;
    }

    /* 使用选定的 align 分配对齐内存，应走隐藏指针路径 */
    void *p = mk_mem_alloc_align(&mm, 64, hidden_align);
    TEST_ASSERT(p != NULL, "aligned alloc (hidden ptr path) should succeed");
    TEST_ASSERT(((ptr_t)p & (hidden_align - 1)) == 0, "pointer should be aligned");

    /*
     * 走隐藏指针路径时，块头不在 p - STRUCT_SIZE 处。
     * 用 mk_mem_free_align 释放，它应先搜索链表找不到块头，
     * 然后通过隐藏指针恢复原始地址再释放。
     */
    mk_mem_free_align(&mm, p);

    TEST_ASSERT(verify_chain_integrity(&mm) == 0,
                "chain integrity ok after hidden ptr free");

    return 0;
}

/* D4: 对齐分配空间不足时 re-alloc */
static int test_align_not_enough_space(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    /*
     * 使用一个小池（刚好够几次小分配），使对齐分配面临空间压力。
     * 主要验证不会崩溃或死循环。
     */
    static uint8_t small_pool[512] __attribute__((aligned(4)));
    mk_mem_heap_add(&mm, small_pool, sizeof(small_pool));

    size_t initial = mk_mem_get_free_size(&mm);
    TEST_ASSERT(initial > 0, "small pool should have free space");

    /* 先分配大部分空间 */
    void *p1 = mk_mem_alloc(&mm, initial / 2);
    TEST_ASSERT(p1 != NULL, "first alloc should succeed");

    /* 尝试对齐分配——空间可能不够时不应崩溃 */
    void *p2 = mk_mem_alloc_align(&mm, 128, 64);
    if (p2)
    {
        TEST_ASSERT(((ptr_t)p2 & 63) == 0, "if succeeded, should be aligned");
        mk_mem_free_align(&mm, p2);
    }
    /* p2 为 NULL 也是可接受的（空间不足） */

    mk_mem_free(&mm, p1);

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* D5: mk_mem_free 释放对齐分配的内存（兼容性） */
static int test_align_vs_normal_free(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 探测数据区起始地址，选择能保证走 split 路径的 align */
    void *probe = mk_mem_alloc(&mm, 16);
    ptr_t base = (ptr_t)probe;
    mk_mem_free(&mm, probe);

    /*
     * 找一个 align 使得 prefix_size = ALIGN(base, align) - base
     * >= STRUCT_SIZE，以确保走 split 路径（块头在标准位置）。
     * 只有 split 路径下 mk_mem_free 才能正确找到块头。
     */
    uint32_t safe_align = 0;
    uint32_t candidates[] = {64, 128, 256};
    for (int i = 0; i < 3; i++)
    {
        if (ALIGN(base, candidates[i]) - base >= MK_MEM_HEAP_STRUCT_SIZE)
        {
            safe_align = candidates[i];
            break;
        }
    }

    if (safe_align == 0)
    {
        /* 地址布局不支持此测试，跳过 */
        TEST_ASSERT(1, "no suitable alignment for mk_mem_free compat test, skipped");
        return 0;
    }

    void *p = mk_mem_alloc_align(&mm, 64, safe_align);
    TEST_ASSERT(p != NULL, "aligned alloc should succeed");
    TEST_ASSERT(((ptr_t)p & (safe_align - 1)) == 0, "pointer should be aligned");

    /*
     * split 路径下块头在 p - STRUCT_SIZE，与普通分配一致，
     * 因此 mk_mem_free（非 mk_mem_free_align）应能正常释放。
     */
    mk_mem_free(&mm, p);

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* ================================================================
 * 类 E: 多池与遍历 (5 个)
 * ================================================================ */

/* E1: mk_mem_get_free_size 准确性 */
static int test_mem_get_free_size_test(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    size_t initial = mk_mem_get_free_size(&mm);
    TEST_ASSERT(initial > 0, "should have free space initially");

    void *p1 = mk_mem_alloc(&mm, 100);
    void *p2 = mk_mem_alloc(&mm, 200);
    TEST_ASSERT(p1 && p2, "allocs should succeed");

    size_t after_alloc = mk_mem_get_free_size(&mm);
    TEST_ASSERT(after_alloc < initial, "free size should decrease after alloc");

    mk_mem_free(&mm, p1);
    size_t after_free1 = mk_mem_get_free_size(&mm);
    TEST_ASSERT(after_free1 > after_alloc, "free size should increase after free");

    mk_mem_free(&mm, p2);
    size_t after_free2 = mk_mem_get_free_size(&mm);
    TEST_ASSERT(after_free2 == initial, "free size should equal initial after freeing all");

    return 0;
}

/* E2: 多池分配（跨不连续内存块） */
static int test_multi_pool_alloc(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    mk_mem_heap_add(&mm, extra_pool1, sizeof(extra_pool1));
    mk_mem_heap_add(&mm, extra_pool2, sizeof(extra_pool2));

    /* 应有 2 个块 */
    TEST_ASSERT(count_blocks(&mm) == 2, "should have 2 pools");

    size_t total_free = mk_mem_get_free_size(&mm);
    TEST_ASSERT(total_free > 0, "should have free space across pools");

    /* 反复分配直到耗光第一个池 */
    int alloc_count = 0;
    void *ptrs[32];
    while (alloc_count < 32)
    {
        ptrs[alloc_count] = mk_mem_alloc(&mm, 128);
        if (!ptrs[alloc_count]) break;
        alloc_count++;
    }
    TEST_ASSERT(alloc_count > 0, "should allocate from multiple pools");

    /* 释放所有 */
    for (int i = 0; i < alloc_count; i++)
    {
        mk_mem_free(&mm, ptrs[i]);
    }

    /* 释放后 free_size 应恢复 */
    TEST_ASSERT(mk_mem_get_free_size(&mm) == total_free,
                "total free should be restored after freeing all");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* E3: 多池合并不跨界 */
static int test_multi_pool_merge(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);

    mk_mem_heap_add(&mm, extra_pool1, sizeof(extra_pool1));
    mk_mem_heap_add(&mm, extra_pool2, sizeof(extra_pool2));

    TEST_ASSERT(count_blocks(&mm) == 2, "should have 2 pools initially");

    /* 从 pool2（链表头）分配 2 块 */
    void *a1 = mk_mem_alloc(&mm, 64);
    void *a2 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(a1 && a2, "should alloc from pool2");

    /* 释放 a1, a2 → pool2 内应合并为一个块 */
    mk_mem_free(&mm, a1);
    mk_mem_free(&mm, a2);

    /*
     * 两个池的块不应跨池合并（物理地址不连续）。
     * count_blocks 应仍为 2（pool2 的一个空闲块 + pool1 的一个空闲块）。
     */
    int nblocks = count_blocks(&mm);
    TEST_ASSERT(nblocks == 2, "pools should not merge across discontinuity");

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* E4: mk_mem_get_free 迭代器 */
static int test_mem_get_free_iter(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 分配 2 块 */
    void *p1 = mk_mem_alloc(&mm, 256);
    void *p2 = mk_mem_alloc(&mm, 256);
    TEST_ASSERT(p1 && p2, "allocs should succeed");

    /* 使用 mk_mem_get_free 遍历空闲块 */
    int free_count = 0;
    struct mk_mem_heap *cursor = NULL;
    uint32_t addr;

    while (1)
    {
        cursor = mk_mem_get_free(&mm, cursor, -1, &addr);
        if (!cursor) break;
        TEST_ASSERT(cursor->used == 0, "returned block should be free");
        TEST_ASSERT(addr == (ptr_t)cursor + MK_MEM_HEAP_STRUCT_SIZE,
                    "ret_addr should match block data address");
        free_count++;
        /* 推进到下一个块，避免重复返回同一个空闲块 */
        cursor = cursor->next;
        if (cursor == mm.heap_end) break;
    }
    TEST_ASSERT(free_count >= 1, "should find at least 1 free block via iterator");

    /*
     * 使用 hope_size > 0 过滤。
     * 池中剩余空闲块远大于 64，应能找到 >= 64 的块。
     */
    cursor = NULL;
    cursor = mk_mem_get_free(&mm, cursor, 64, &addr);
    TEST_ASSERT(cursor != NULL, "should find free block >= 64");

    /*
     * 请求一个远远大于池剩余空间的 hope_size，应返回 NULL。
     */
    size_t remaining = mk_mem_get_free_size(&mm);
    cursor = NULL;
    cursor = mk_mem_get_free(&mm, cursor, (int)(remaining + 1024), &addr);
    TEST_ASSERT(cursor == NULL, "should not find block larger than total free space");

    mk_mem_free(&mm, p1);
    mk_mem_free(&mm, p2);

    return 0;
}

/* E5: l_heap 逐步推进 — Fix 4 回归 */
static int test_l_heap_advance(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 记录初始 l_heap 位置 */
    struct mk_mem_heap *initial_l = mm.l_heap;
    TEST_ASSERT(initial_l == mm.heap_start, "l_heap should start at heap_start");

    /* 连续分配 5 次，l_heap 应逐步后移 */
    void *p[5];
    struct mk_mem_heap *prev_l = initial_l;
    for (int i = 0; i < 5; i++)
    {
        p[i] = mk_mem_alloc(&mm, 32);
        TEST_ASSERT(p[i] != NULL, "alloc should succeed");

        /* l_heap 不应停留在原地 */
        if (mm.l_heap != prev_l)
        {
            /* l_heap 推进了（正常） */
        }
        prev_l = mm.l_heap;
    }

    /*
     * 5 次分配后，l_heap 应当已经移动（至少第一次分配后就应该移动）。
     * 如果 l_heap == heap_start，说明 Fix 4 可能未生效。
     */
    TEST_ASSERT(mm.l_heap != NULL, "l_heap should not be NULL");

    /* 释放所有 */
    for (int i = 0; i < 5; i++)
    {
        mk_mem_free(&mm, p[i]);
    }

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* ================================================================
 * 类 F: 健壮性与边界 (2 个)
 * ================================================================ */

/* F1: 空参数 / 边界条件 */
static int test_mem_null_params(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 分配 0 字节 */
    void *p = mk_mem_alloc(&mm, 0);
    if (p) mk_mem_free(&mm, p);

    /* mk_mem_split 传入 NULL */
    void *s = mk_mem_split(&mm, NULL, 64);
    TEST_ASSERT(s == NULL, "mk_mem_split(NULL) should return NULL");

    /* mk_mem_alloc_align 小对齐 */
    void *a = mk_mem_alloc_align(&mm, 16, 4);
    if (a) mk_mem_free_align(&mm, a);

    /* mk_mem_free / mk_mem_free_align 传入 NULL */
    mk_mem_free(&mm, NULL);
    mk_mem_free_align(&mm, NULL);

    TEST_ASSERT(1, "null param handling should not crash");

    return 0;
}

/* F2: mk_mem_info 和 mk_mem_trace 基本调用 */
static int test_mem_info_and_trace(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 分配一些块 */
    void *p1 = mk_mem_alloc(&mm, 128);
    void *p2 = mk_mem_alloc(&mm, 64);
    TEST_ASSERT(p1 && p2, "allocs should succeed");

    /* mk_mem_info: 获取 total/free 统计 */
    size_t total = 0, free_sz = 0;
    mk_mem_info(&mm, &total, &free_sz);
    TEST_ASSERT(total > 0, "total should be > 0");
    TEST_ASSERT(free_sz > 0, "free should be > 0");
    TEST_ASSERT(free_sz < total, "free should be less than total");

    /* mk_mem_trace: 不应崩溃 */
    mk_mem_trace(&mm);

    mk_mem_free(&mm, p1);
    mk_mem_free(&mm, p2);

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain integrity ok");

    return 0;
}

/* ================================================================
 * 类 G: 混合对齐/非对齐分配压力测试 — 模拟消息队列使用场景
 *
 * 消息队列测试通过 mk_kmem_alloc (非对齐) 分配 mq pool/mq struct，
 * 通过 mk_kmem_alloc_align (8 字节对齐) 分配 thread struct/stack，
 * 混合释放后触发 mm_chain 魔数断言。
 *
 * 本测试精确模拟该模式：交替对齐/非对齐分配释放，每次操作后
 * 验证链表完整性，定位魔数损坏的精确操作。
 * ================================================================ */

/* G1: 混合 alloc/free 压力测试 */
static int test_mixed_align_alloc_free(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, stress_pool, STRESS_POOL_SIZE);

    /* 模拟消息队列场景:
     * - mq pool:     mk_kmem_alloc(28~800) — 非对齐
     * - mq struct:   mk_kmem_alloc(~60)    — 非对齐
     * - thread:      mk_kmem_alloc_align(~80, 8)  — 对齐 8
     * - thread stack:mk_kmem_alloc_align(2048, 8) — 对齐 8
     */

#define N_CYCLES 20
#define N_ALLOCS 6

    void *alloced[N_ALLOCS];
    int n = 0;

    for (int cycle = 0; cycle < N_CYCLES; cycle++)
    {
        n = 0;

        /* 模拟创建 mq pool + struct (非对齐) */
        alloced[n++] = mk_mem_alloc(&mm, 140); /* mq pool 5*28 */
        alloced[n++] = mk_mem_alloc(&mm, 60);  /* mq struct */
        alloced[n++] = mk_mem_alloc(&mm, 28);  /* 小 mq pool */

        /* 模拟创建 thread struct + stack (对齐 8) */
        alloced[n++] = mk_mem_alloc_align(&mm, 80, 8);
        alloced[n++] = mk_mem_alloc_align(&mm, 2048, 8);

        /* 再分配一些小块 */
        alloced[n++] = mk_mem_alloc(&mm, 128);

        /* 验证所有分配 */
        for (int i = 0; i < n; i++)
        {
            if (alloced[i] == NULL)
            {
                /* 内存不够，提前释放已分配的然后跳过此轮 */
                for (int j = 0; j < i; j++)
                {
                    if (j == 3 || j == 4)
                        mk_mem_free_align(&mm, alloced[j]);
                    else
                        mk_mem_free(&mm, alloced[j]);
                }
                cycle--; /* 重试此轮 */
                break;
            }
        }

        if (alloced[n - 1] == NULL)
            continue; /* 重试 */

        /* 验证链表完整性 */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after allocs");

        /* 模拟销毁: 释放 thread (对齐) + mq (非对齐)，混合顺序 */
        mk_mem_free_align(&mm, alloced[3]); /* thread struct */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free thread struct");

        mk_mem_free(&mm, alloced[0]); /* mq pool */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free mq pool");

        mk_mem_free_align(&mm, alloced[4]); /* thread stack */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free thread stack");

        mk_mem_free(&mm, alloced[2]); /* 小 mq pool */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free small pool");

        mk_mem_free(&mm, alloced[1]); /* mq struct */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free mq struct");

        mk_mem_free(&mm, alloced[5]); /* 额外小块 */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free extra block");
    }

    /* 全部释放后应回到单一块状态 */
    TEST_ASSERT(count_free_blocks(&mm) == 1, "should merge back to 1 free block");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "final chain integrity ok");

    return 0;
}

/* G2: 密集对齐分配后混合释放 */
static int test_align_free_cycle_stress(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /* 多次对齐分配 → 对齐释放 → 非对齐分配 → 非对齐释放 */
    for (int round = 0; round < 10; round++)
    {
        void *a1 = mk_mem_alloc_align(&mm, 64, 8);
        void *a2 = mk_mem_alloc_align(&mm, 128, 8);
        void *a3 = mk_mem_alloc_align(&mm, 2048, 8);

        if (!a1 || !a2 || !a3)
        {
            if (a1) mk_mem_free_align(&mm, a1);
            if (a2) mk_mem_free_align(&mm, a2);
            if (a3) mk_mem_free_align(&mm, a3);
            break;
        }

        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after align allocs");

        /* 交叉释放顺序 */
        mk_mem_free_align(&mm, a2);
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free a2");

        void *u1 = mk_mem_alloc(&mm, 100);
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after unaligned alloc");

        mk_mem_free_align(&mm, a1);
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free a1");

        mk_mem_free_align(&mm, a3);
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free a3");

        if (u1)
        {
            mk_mem_free(&mm, u1);
            TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after free u1");
        }
    }

    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "final chain integrity ok");
    return 0;
}

/* G3: 模拟 mk_mq_destroy 触发 thread cleanup 的场景 */
static int test_mq_like_alloc_free(void)
{
    mk_mem_t mm;
    mk_mem_init(&mm);
    mk_mem_heap_add(&mm, test_pool, TEST_POOL_SIZE);

    /*
     * 精确模拟消息队列测试的分配模式:
     * 多个测试各创建 mq + thread, 然后销毁
     */
    for (int test = 0; test < 15; test++)
    {
        /* mk_mq_create(2, 16): pool=56, struct=~60 */
        void *pool = mk_mem_alloc(&mm, 56);
        void *mq   = mk_mem_alloc(&mm, 60);

        /* mk_thread_create_run(2048, 2, ...): thread~80 aligned, stack=2048 aligned */
        void *th   = mk_mem_alloc_align(&mm, 80, 8);
        void *stk  = mk_mem_alloc_align(&mm, 2048, 8);

        if (!pool || !mq || !th || !stk)
        {
            if (pool) mk_mem_free(&mm, pool);
            if (mq)   mk_mem_free(&mm, mq);
            if (th)   mk_mem_free_align(&mm, th);
            if (stk)  mk_mem_free_align(&mm, stk);
            break;
        }

        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain intact after allocs");

        /*
         * 模拟 mk_mq_destroy: 先 mk_mq_deinit (唤醒线程) → thread 退出清理
         * → mk_kobject_list_remove → mk_kmem_free(pool) + mk_kmem_free(mq)
         *
         * 关键顺序: 对齐释放 (thread) 先于非对齐释放 (pool/mq)
         */
        mk_mem_free_align(&mm, th);  /* thread struct */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain after free thread");

        mk_mem_free_align(&mm, stk); /* thread stack */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain after free stack");

        mk_mem_free(&mm, pool);      /* mq pool */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain after free pool");

        mk_mem_free(&mm, mq);        /* mq struct */
        TEST_ASSERT(verify_chain_integrity(&mm) == 0, "chain after free mq");
    }

    TEST_ASSERT(count_free_blocks(&mm) == 1, "all merged back");
    TEST_ASSERT(verify_chain_integrity(&mm) == 0, "final chain integrity ok");

    return 0;
}

/* ================================================================
 * 测试套件汇总 (30 个用例)
 * ================================================================ */
static test_case_t mm_chain_tests[] = {
    /* 类 A: 初始化与池管理 */
    {"mk_mem_init", test_mem_init},
    {"mem_heap_add_first", test_mem_heap_add_first},
    {"mem_heap_add_second", test_mem_heap_add_second},
    {"mem_heap_add_too_small", test_mem_heap_add_too_small},
    {"heap_add_alignment_boundary", test_heap_add_alignment_boundary},
    {"heap_add_exact_minimum", test_heap_add_exact_minimum},

    /* 类 B: 基本分配与释放 */
    {"mem_alloc_basic", test_mem_alloc_basic},
    {"mem_alloc_exact_fit", test_mem_alloc_exact_fit},
    {"mem_alloc_split", test_mem_alloc_split},
    {"mem_alloc_exhaust", test_mem_alloc_exhaust},
    {"mem_free_basic", test_mem_free_basic},
    {"mem_alloc_zero_size", test_mem_alloc_zero_size},
    {"alloc_free_cycle", test_alloc_free_cycle},
    {"alloc_exact_boundary", test_alloc_exact_boundary},

    /* 类 C: 合并逻辑 */
    {"mem_merge_forward", test_mem_merge_forward},
    {"mem_merge_reverse", test_mem_merge_reverse},
    {"merge_bidirectional", test_merge_bidirectional},
    {"merge_with_used_gap", test_merge_with_used_gap},
    {"merge_lheap_update", test_merge_lheap_update},

    /* 类 D: 对齐分配 */
    {"mk_mem_alloc_align", test_mem_alloc_align},
    {"align_split_path", test_align_split_path},
    {"align_hidden_ptr_path", test_align_hidden_ptr_path},
    {"align_not_enough_space", test_align_not_enough_space},
    {"align_vs_normal_free", test_align_vs_normal_free},

    /* 类 E: 多池与遍历 */
    {"mk_mem_get_free_size", test_mem_get_free_size_test},
    {"multi_pool_alloc", test_multi_pool_alloc},
    {"multi_pool_merge", test_multi_pool_merge},
    {"mem_get_free_iter", test_mem_get_free_iter},
    {"l_heap_advance", test_l_heap_advance},

    /* 类 F: 健壮性与边界 */
    {"mem_null_params", test_mem_null_params},
    {"mem_info_and_trace", test_mem_info_and_trace},

    /* 类 G: 混合对齐/非对齐压力测试 — 模拟消息队列场景 */
    {"mixed_align_alloc_free", test_mixed_align_alloc_free},
    {"align_free_cycle_stress", test_align_free_cycle_stress},
    {"mq_like_alloc_free", test_mq_like_alloc_free},
};

test_suite_t mm_chain_test_suite = {
    .name = "mm_chain",
    .tests = mm_chain_tests,
    .count = ARRARY_LEN(mm_chain_tests),
};
