/**
 * @file test_libc_malloc.c
 * @brief libc 内存分配器测试 (malloc / TLSF)
 *
 * 覆盖 stdlib 中的 malloc/free/calloc/realloc/aligned_alloc，
 * 以及 TLSF 直接 API (tlsf_create, tlsf_add_pool, tlsf_malloc 等)。
 */

#include "test_fw.h"
#include <stdlib.h>
#include <string.h>

/*
 * TLSF 直接 API 前向声明 (tlsf.h 是 libc 内部头文件，
 * 测试代码通过链接 libc 获取实现，此处仅声明所需的类型和函数)
 */
typedef void *tlsf_t;
typedef void *pool_t;

tlsf_t tlsf_create(void *mem);
tlsf_t tlsf_create_with_pool(void *mem, size_t bytes);
void   tlsf_destroy(tlsf_t tlsf);
pool_t tlsf_get_pool(tlsf_t tlsf);
pool_t tlsf_add_pool(tlsf_t tlsf, void *mem, size_t bytes);
void   tlsf_remove_pool(tlsf_t tlsf, pool_t pool);
void  *tlsf_malloc(tlsf_t tlsf, size_t bytes);
void  *tlsf_memalign(tlsf_t tlsf, size_t align, size_t bytes);
void  *tlsf_realloc(tlsf_t tlsf, void *ptr, size_t size);
void   tlsf_free(tlsf_t tlsf, void *ptr);
size_t tlsf_block_size(void *ptr);
size_t tlsf_size(void);
size_t tlsf_align_size(void);
size_t tlsf_block_size_min(void);
size_t tlsf_block_size_max(void);
size_t tlsf_pool_overhead(void);
size_t tlsf_alloc_overhead(void);
int    tlsf_check(tlsf_t tlsf);
int    tlsf_check_pool(pool_t pool);

/* ================================================================
 * 辅助: TLSF 原始池 (绕过标准 malloc 的懒初始化)
 * ================================================================ */

#define TLSF_POOL_SIZE (8 * 1024)

/* 用于 TLSF 直接 API 测试的静态内存池 */
static unsigned char tlsf_test_pool[TLSF_POOL_SIZE];
static unsigned char tlsf_extra_pool[TLSF_POOL_SIZE];

/* ================================================================
 * malloc / free — 基本分配与释放
 * ================================================================ */

static int test_malloc_free_basic(void)
{
    void *p = malloc(128);
    TEST_ASSERT(p != NULL, "malloc 128 bytes");
    if (p)
    {
        memset(p, 0xAB, 128);
        free(p);
    }
    return 0;
}

static int test_malloc_zero(void)
{
    /* malloc(0) 行为是实现定义的，通常返回非 NULL 可释放指针或 NULL */
    void *p = malloc(0);
    if (p)
        free(p);
    /* 不崩溃即可 */
    TEST_ASSERT(1, "malloc(0) handled");
    return 0;
}

static int test_malloc_small(void)
{
    void *p = malloc(1);
    TEST_ASSERT(p != NULL, "malloc 1 byte");
    if (p)
        free(p);
    return 0;
}

static int test_malloc_multiple(void)
{
    void *p1, *p2, *p3;

    /* 堆仅 4KB，TLSF 控制结构占用约 2KB，可用约 2KB */
    p1 = malloc(64);
    p2 = malloc(32);
    p3 = malloc(128);

    TEST_ASSERT(p1 != NULL, "malloc multi p1");
    TEST_ASSERT(p2 != NULL, "malloc multi p2");
    TEST_ASSERT(p3 != NULL, "malloc multi p3");

    /* 验证各块互不重叠 */
    if (p1 && p2 && p3)
    {
        memset(p1, 0x11, 64);
        memset(p2, 0x22, 32);
        memset(p3, 0x33, 128);
        unsigned char *b1 = (unsigned char *)p1;
        TEST_ASSERT_EQ(b1[0], 0x11, "malloc multi p1 intact");
        unsigned char *b2 = (unsigned char *)p2;
        TEST_ASSERT_EQ(b2[0], 0x22, "malloc multi p2 intact");
        unsigned char *b3 = (unsigned char *)p3;
        TEST_ASSERT_EQ(b3[0], 0x33, "malloc multi p3 intact");
    }

    free(p3);
    free(p2);
    free(p1);
    return 0;
}

/*
 * test_free_after_free 已移除:
 * TLSF 对 double-free 有 assert(!block_is_free(block)) 保护，
 * 触发后会调用 __assert_fail 陷入死循环，不属于可安全测试的行为。
 * double-free 是 C 标准的未定义行为，TLSF 的 assert 是正确的防御措施。
 */

/* ================================================================
 * calloc — 分配并清零
 * ================================================================ */

static int test_calloc_basic(void)
{
    int *p = (int *)calloc(10, sizeof(int));
    TEST_ASSERT(p != NULL, "calloc 10 ints");
    if (p)
    {
        for (int i = 0; i < 10; i++)
            TEST_ASSERT_FMT(p[i] == 0, "calloc zeroed [%d]", i);
        free(p);
    }
    return 0;
}

static int test_calloc_zero_size(void)
{
    void *p = calloc(0, 4);
    if (p) free(p);
    TEST_ASSERT(1, "calloc(0,4) handled");
    return 0;
}

static int test_calloc_zero_elem(void)
{
    void *p = calloc(10, 0);
    if (p) free(p);
    TEST_ASSERT(1, "calloc(10,0) handled");
    return 0;
}

/* ================================================================
 * realloc
 * ================================================================ */

static int test_realloc_grow(void)
{
    void *p = malloc(16);
    TEST_ASSERT(p != NULL, "malloc before realloc grow");
    if (!p) return 0;

    memset(p, 0xAB, 16);
    void *q = realloc(p, 256);
    TEST_ASSERT(q != NULL, "realloc grow");
    if (q)
    {
        /* 前 16 字节应被保留 */
        unsigned char *bq = (unsigned char *)q;
        TEST_ASSERT_EQ(bq[0], 0xAB, "realloc grow preserved first byte");
        TEST_ASSERT_EQ(bq[15], 0xAB, "realloc grow preserved last byte");
        free(q);
    }
    else
    {
        free(p);
    }
    return 0;
}

static int test_realloc_shrink(void)
{
    void *p = malloc(256);
    TEST_ASSERT(p != NULL, "malloc before realloc shrink");
    if (!p) return 0;

    memset(p, 0xCD, 256);
    void *q = realloc(p, 16);
    TEST_ASSERT(q != NULL, "realloc shrink");
    if (q)
    {
        unsigned char *bq = (unsigned char *)q;
        TEST_ASSERT_EQ(bq[0], 0xCD, "realloc shrink preserved");
        free(q);
    }
    else
    {
        free(p);
    }
    return 0;
}

static int test_realloc_as_malloc(void)
{
    /* realloc(NULL, size) 等同 malloc(size) */
    void *p = realloc(NULL, 128);
    TEST_ASSERT(p != NULL, "realloc NULL acts as malloc");
    if (p)
        free(p);
    return 0;
}

static int test_realloc_to_zero(void)
{
    /* realloc(ptr, 0) 等同 free(ptr)，可能返回 NULL */
    void *p = malloc(64);
    TEST_ASSERT(p != NULL, "malloc before realloc to zero");
    if (p)
    {
        void *q = realloc(p, 0);
        (void)q;
        /* 不崩溃即可 */
    }
    return 0;
}

/* ================================================================
 * aligned_alloc
 * ================================================================ */

static int test_aligned_alloc_basic(void)
{
    void *p = aligned_alloc(16, 128);
    TEST_ASSERT(p != NULL, "aligned_alloc 16, 128");
    if (p)
    {
        /* 验证对齐 */
        unsigned long addr = (unsigned long)p;
        TEST_ASSERT((addr & 15) == 0, "aligned_alloc 16-byte aligned");
        memset(p, 0, 128);
        free(p);
    }
    return 0;
}

static int test_aligned_alloc_large(void)
{
    /* 堆仅 4KB，使用 512 避免 OOM */
    void *p = aligned_alloc(32, 512);
    TEST_ASSERT(p != NULL, "aligned_alloc 32, 512");
    if (p)
    {
        unsigned long addr = (unsigned long)p;
        TEST_ASSERT((addr & 31) == 0, "aligned_alloc 32-byte aligned");
        free(p);
    }
    return 0;
}

/* ================================================================
 * TLSF 直接 API 测试
 * ================================================================ */

static int test_tlsf_create_basic(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));

    tlsf_t t = tlsf_create(tlsf_test_pool);
    TEST_ASSERT(t != NULL, "tlsf_create");

    if (t)
    {
        int ok = tlsf_check(t);
        TEST_ASSERT(ok == 0, "tlsf_check empty pool OK");
    }

    return 0;
}

static int test_tlsf_create_with_pool(void)
{
    static unsigned char pool[4096];
    memset(pool, 0, sizeof(pool));

    tlsf_t t = tlsf_create_with_pool(pool, sizeof(pool));
    TEST_ASSERT(t != NULL, "tlsf_create_with_pool");

    if (t)
    {
        int ok = tlsf_check(t);
        TEST_ASSERT(ok == 0, "tlsf_check with pool OK");
    }
    return 0;
}

static int test_tlsf_add_pool(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));
    memset(tlsf_extra_pool, 0, sizeof(tlsf_extra_pool));

    tlsf_t t = tlsf_create(tlsf_test_pool);
    TEST_ASSERT(t != NULL, "tlsf_create for add_pool");
    if (!t) return 0;

    pool_t extra = tlsf_add_pool(t, tlsf_extra_pool, sizeof(tlsf_extra_pool));
    TEST_ASSERT(extra != NULL, "tlsf_add_pool returns pool");
    if (extra)
    {
        int ok = tlsf_check(t);
        TEST_ASSERT(ok == 0, "tlsf_check after add_pool OK");
    }
    return 0;
}

static int test_tlsf_get_pool(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));

    tlsf_t t = tlsf_create_with_pool(tlsf_test_pool, sizeof(tlsf_test_pool));
    TEST_ASSERT(t != NULL, "tlsf_create_with_pool for get_pool");
    if (!t) return 0;

    pool_t pool = tlsf_get_pool(t);
    TEST_ASSERT(pool != NULL, "tlsf_get_pool returns a pool");
    return 0;
}

static int test_tlsf_malloc_free(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));

    tlsf_t t = tlsf_create_with_pool(tlsf_test_pool, sizeof(tlsf_test_pool));
    TEST_ASSERT(t != NULL, "tlsf_create_with_pool for alloc");
    if (!t) return 0;

    void *p1 = tlsf_malloc(t, 128);
    void *p2 = tlsf_malloc(t, 64);
    void *p3 = tlsf_malloc(t, 256);

    TEST_ASSERT(p1 != NULL, "tlsf_malloc p1");
    TEST_ASSERT(p2 != NULL, "tlsf_malloc p2");
    TEST_ASSERT(p3 != NULL, "tlsf_malloc p3");

    tlsf_free(t, p1);
    tlsf_free(t, p2);
    tlsf_free(t, p3);

    int ok = tlsf_check(t);
    TEST_ASSERT(ok == 0, "tlsf_check after alloc/free OK");
    return 0;
}

static int test_tlsf_realloc(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));

    tlsf_t t = tlsf_create_with_pool(tlsf_test_pool, sizeof(tlsf_test_pool));
    TEST_ASSERT(t != NULL, "tlsf_create_with_pool for realloc");
    if (!t) return 0;

    void *p = tlsf_malloc(t, 32);
    TEST_ASSERT(p != NULL, "tlsf_malloc before realloc");
    if (!p) return 0;

    memset(p, 0xAB, 32);
    void *q = tlsf_realloc(t, p, 128);
    TEST_ASSERT(q != NULL, "tlsf_realloc grow");
    if (q)
    {
        unsigned char *bq = (unsigned char *)q;
        TEST_ASSERT_EQ(bq[0], 0xAB, "tlsf_realloc preserved data");
        tlsf_free(t, q);
    }
    else
    {
        tlsf_free(t, p);
    }
    return 0;
}

static int test_tlsf_block_size(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));

    tlsf_t t = tlsf_create_with_pool(tlsf_test_pool, sizeof(tlsf_test_pool));
    if (!t) return 0;

    void *p = tlsf_malloc(t, 128);
    TEST_ASSERT(p != NULL, "tlsf_malloc for block_size");
    if (p)
    {
        size_t s = tlsf_block_size(p);
        /* block_size >= 请求大小 (包含 TLSF 开销) */
        TEST_ASSERT_FMT(s >= 128, "tlsf_block_size >= 128: got %u", (unsigned)s);
        tlsf_free(t, p);
    }
    return 0;
}

static int test_tlsf_info_functions(void)
{
    /* 信息函数不崩溃即可 */
    size_t sz  = tlsf_size();
    size_t as  = tlsf_align_size();
    size_t min = tlsf_block_size_min();
    size_t max = tlsf_block_size_max();
    size_t po  = tlsf_pool_overhead();
    size_t ao  = tlsf_alloc_overhead();

    TEST_ASSERT(sz > 0, "tlsf_size > 0");
    TEST_ASSERT(as > 0, "tlsf_align_size > 0");
    TEST_ASSERT(min > 0, "tlsf_block_size_min > 0");
    TEST_ASSERT(max > min, "tlsf_block_size_max > min");
    TEST_ASSERT_FMT(po > 0, "tlsf_pool_overhead > 0: %u", (unsigned)po);
    TEST_ASSERT_FMT(ao > 0, "tlsf_alloc_overhead > 0: %u", (unsigned)ao);

    return 0;
}

static int test_tlsf_memalign(void)
{
    memset(tlsf_test_pool, 0, sizeof(tlsf_test_pool));

    tlsf_t t = tlsf_create_with_pool(tlsf_test_pool, sizeof(tlsf_test_pool));
    if (!t) return 0;

    void *p = tlsf_memalign(t, 64, 256);
    TEST_ASSERT(p != NULL, "tlsf_memalign 64, 256");
    if (p)
    {
        unsigned long addr = (unsigned long)p;
        TEST_ASSERT((addr & 63) == 0, "tlsf_memalign 64-byte aligned");
        tlsf_free(t, p);
    }
    return 0;
}

/* ================================================================
 * 综合: 碎片化后的大块分配
 * ================================================================ */

static int test_malloc_fragmentation(void)
{
    /* 堆仅 4KB，TLSF 控制结构~2KB，可用~2KB，仅分配 6 小块 */
    void *ptrs[6];

    for (int i = 0; i < 6; i++)
    {
        ptrs[i] = malloc(64 + (i % 3) * 32);
        TEST_ASSERT_FMT(ptrs[i] != NULL, "frag alloc [%d]", i);
    }

    /* 释放奇数索引，制造碎片 */
    for (int i = 0; i < 6; i += 2)
    {
        if (ptrs[i]) { free(ptrs[i]); ptrs[i] = NULL; }
    }

    /* 合并后应能分配中等大小的块 */
    void *big = malloc(256);
    TEST_ASSERT(big != NULL, "frag big alloc after frees");
    if (big) free(big);

    for (int i = 0; i < 6; i++)
        if (ptrs[i]) free(ptrs[i]);
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t tests_libc_malloc[] = {
    /* stdlib malloc/free */
    TEST_CASE(test_malloc_free_basic),
    TEST_CASE(test_malloc_zero),
    TEST_CASE(test_malloc_small),
    TEST_CASE(test_malloc_multiple),
    /* calloc */
    TEST_CASE(test_calloc_basic),
    TEST_CASE(test_calloc_zero_size),
    TEST_CASE(test_calloc_zero_elem),
    /* realloc */
    TEST_CASE(test_realloc_grow),
    TEST_CASE(test_realloc_shrink),
    TEST_CASE(test_realloc_as_malloc),
    TEST_CASE(test_realloc_to_zero),
    /* aligned_alloc */
    TEST_CASE(test_aligned_alloc_basic),
    TEST_CASE(test_aligned_alloc_large),
    /* 碎片化 */
    TEST_CASE(test_malloc_fragmentation),
    /* TLSF 直接 API */
    TEST_CASE(test_tlsf_create_basic),
    TEST_CASE(test_tlsf_create_with_pool),
    TEST_CASE(test_tlsf_add_pool),
    TEST_CASE(test_tlsf_get_pool),
    TEST_CASE(test_tlsf_malloc_free),
    TEST_CASE(test_tlsf_realloc),
    TEST_CASE(test_tlsf_block_size),
    TEST_CASE(test_tlsf_info_functions),
    TEST_CASE(test_tlsf_memalign),
};

const test_suite_t g_suite_libc_malloc = {
    .name  = "libc: Malloc / TLSF",
    .tests = tests_libc_malloc,
    .count = sizeof(tests_libc_malloc) / sizeof(tests_libc_malloc[0]),
};
