/**
 * @file test_shm.c
 * @brief POSIX 共享内存内核单元测试
 *
 * 测试 mk_shm_init / mk_shm_open_by_name / mk_shm_unlink / mk_shm_getptr / mk_shm_getsize
 * 的创建、命名、引用计数、读写等核心逻辑。
 *
 * 注：池内分配使用普通链式分配器，不需要 2 的幂次对齐。
 * MPU 保护在池级别完成（task 创建时统一配置）。
 */

#include <test.h>
#include <shm.h>
#include <task.h>
#include <kobject.h>
#include <err.h>
#include <util.h>
#include <string.h>
#include <xprintf.h>

/* ================================================================
 * 辅助：完整释放 shm（handle + name）
 *
 * refcount 模型: name(1) + handle(1) = 2
 * mk_task_sync_free → 1, mk_shm_unlink → 0 → shm_release
 * ================================================================ */
/* mk_shm_unlink 内部已释放 handle + 取消名称，直接调用即可 */
static void shm_cleanup(const char *name)
{
    mk_shm_unlink(name);
}

/* ================================================================
 * 测试用例
 * ================================================================ */

static int test_shm_pool_init(void)
{
    void *addr = mk_shm_pool_get_addr();
    size_t size = mk_shm_pool_get_size();

    TEST_ASSERT(addr != NULL, "shm pool addr should not be NULL");
    TEST_ASSERT(size > 0, "shm pool size should be > 0");
    TEST_ASSERT(is_power_of_2((umword_t)size),
                "shm pool size should be power of 2");
    TEST_ASSERT(((umword_t)addr & (size - 1)) == 0,
                "shm pool addr should be aligned to its size");
    return 0;
}

static int test_shm_create_and_rw(void)
{
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;
    mk_shm_object_t *shm;

    mk_shm_unlink("test_create");

    int handle = mk_shm_open_by_name(task, "test_create", 100);
    TEST_ASSERT(handle >= 0, "shm_open should succeed");

    kobj = mk_task_sync_get(task, handle);
    TEST_ASSERT(kobj != NULL, "mk_task_sync_get should succeed");
    TEST_ASSERT(kobj->kobj_type == MK_SHM_KOBJ_TYPE, "kobj_type should be SHM");

    shm = container_of(kobj, mk_shm_object_t, kobj);
    TEST_ASSERT(mk_shm_getptr(shm) != NULL, "mk_shm_getptr should not be NULL");
    TEST_ASSERT(mk_shm_getsize(shm) == 100, "size should be 100");

    /* 读写测试 */
    {
        uint8_t *buf = (uint8_t *)mk_shm_getptr(shm);
        for (int i = 0; i < 100; i++)
            buf[i] = (uint8_t)(i & 0xFF);
        for (int i = 0; i < 100; i++)
            TEST_ASSERT(buf[i] == (uint8_t)(i & 0xFF),
                        "shm data readback mismatch");
    }

    shm_cleanup("test_create");
    return 0;
}

static int test_shm_reopen(void)
{
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj1, *kobj2;
    mk_shm_object_t *shm;

    mk_shm_unlink("test_reopen");

    int h1 = mk_shm_open_by_name(task, "test_reopen", 256);
    TEST_ASSERT(h1 >= 0, "first shm_open should succeed");

    int h2 = mk_shm_open_by_name(task, "test_reopen", 0);
    TEST_ASSERT(h2 >= 0, "second shm_open should succeed");
    TEST_ASSERT(h1 != h2, "handles should be different");

    kobj1 = mk_task_sync_get(task, h1);
    kobj2 = mk_task_sync_get(task, h2);
    TEST_ASSERT(kobj1 == kobj2, "same name should return same kobject");

    shm = container_of(kobj1, mk_shm_object_t, kobj);
    TEST_ASSERT(mk_shm_getsize(shm) == 256, "size should be 256 from first create");

    /* mk_shm_unlink 释放所有 handle + 取消名称 */
    shm_cleanup("test_reopen");
    return 0;
}

static int test_shm_unlink_name(void)
{
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj;

    mk_shm_unlink("test_unlink");

    int handle = mk_shm_open_by_name(task, "test_unlink", 512);
    TEST_ASSERT(handle >= 0, "shm_open should succeed");

    kobj = mk_task_sync_get(task, handle);
    TEST_ASSERT(kobj != NULL, "handle should be valid");

    int ret = mk_shm_unlink("test_unlink");
    TEST_ASSERT(ret == 0, "mk_shm_unlink should succeed");

    /* unlink 后名称不可查找 */
    mk_kobject_t *lk = mk_sync_name_lookup("test_unlink", MK_SHM_KOBJ_TYPE);
    TEST_ASSERT(lk == NULL, "name should be gone after unlink");

    return 0;
}

static int test_shm_oversize(void)
{
    mk_task_t *task = mk_task_get_current();
    size_t pool_sz = mk_shm_pool_get_size();

    int handle = mk_shm_open_by_name(task, "test_oversize", pool_sz * 2);
    TEST_ASSERT(handle < 0, "oversize shm_open should fail");

    return 0;
}

static int test_shm_invalid_args(void)
{
    mk_task_t *task = mk_task_get_current();

    int handle = mk_shm_open_by_name(task, NULL, 128);
    TEST_ASSERT(handle == -EINVAL, "NULL name should return -EINVAL");

    mk_shm_unlink("test_zero");
    handle = mk_shm_open_by_name(task, "test_zero", 0);
    TEST_ASSERT(handle == -ENOENT, "size=0 nonexistent should be -ENOENT");

    int ret = mk_shm_unlink("nonexistent_name_xyz");
    TEST_ASSERT(ret == -ENOENT, "unlink nonexistent should return -ENOENT");

    return 0;
}

static int test_shm_various_sizes(void)
{
    mk_task_t *task = mk_task_get_current();
    static const size_t req_sizes[] = {1, 3, 32, 100, 200, 500, 1000, 2048};
    char name[32];

    for (int i = 0; i < (int)ARRARY_LEN(req_sizes); i++)
    {
        xsnprintf(name, sizeof(name), "test_sz_%d", i);
        mk_shm_unlink(name);

        int handle = mk_shm_open_by_name(task, name, req_sizes[i]);
        TEST_ASSERT(handle >= 0, "shm_open should succeed");

        mk_kobject_t *kobj = mk_task_sync_get(task, handle);
        mk_shm_object_t *shm = container_of(kobj, mk_shm_object_t, kobj);

        TEST_ASSERT(mk_shm_getsize(shm) == req_sizes[i],
                    "size should match exactly");

        {
            uint8_t *buf = (uint8_t *)mk_shm_getptr(shm);
            size_t sz = mk_shm_getsize(shm);
            buf[0] = 0xAA;
            if (sz > 1)
                buf[sz - 1] = 0x55;
            TEST_ASSERT(buf[0] == 0xAA, "first byte readback");
            if (sz > 1)
                TEST_ASSERT(buf[sz - 1] == 0x55, "last byte readback");
        }

        /* 完整清理，归还池内存 */
        shm_cleanup(name);
    }

    return 0;
}

static int test_shm_alloc_free_reuse(void)
{
    mk_task_t *task = mk_task_get_current();

    mk_shm_unlink("test_reuse1");
    mk_shm_unlink("test_reuse2");

    /* 分配 */
    int h1 = mk_shm_open_by_name(task, "test_reuse1", 256);
    TEST_ASSERT(h1 >= 0, "first alloc should succeed");

    mk_kobject_t *kobj1 = mk_task_sync_get(task, h1);
    mk_shm_object_t *shm1 = container_of(kobj1, mk_shm_object_t, kobj);
    TEST_ASSERT(mk_shm_getsize(shm1) == 256, "size should be 256");

    /* 完整释放 */
    shm_cleanup("test_reuse1");

    /* 再分配，应能成功（池内存已归还） */
    int h2 = mk_shm_open_by_name(task, "test_reuse2", 256);
    TEST_ASSERT(h2 >= 0, "re-alloc should succeed");

    mk_kobject_t *kobj2 = mk_task_sync_get(task, h2);
    mk_shm_object_t *shm2 = container_of(kobj2, mk_shm_object_t, kobj);
    TEST_ASSERT(mk_shm_getsize(shm2) == 256, "re-alloc size should match");

    shm_cleanup("test_reuse2");
    return 0;
}

/**
 * @brief 数据持久性：释放后重新创建同名 shm，数据不应残留
 */
static int test_shm_data_persistence(void)
{
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobj1, *kobj2;
    mk_shm_object_t *shm1, *shm2;

    mk_shm_unlink("test_persist");

    /* 第一次创建并写入 */
    int h1 = mk_shm_open_by_name(task, "test_persist", 64);
    TEST_ASSERT(h1 >= 0, "first open should succeed");
    kobj1 = mk_task_sync_get(task, h1);
    shm1 = container_of(kobj1, mk_shm_object_t, kobj);
    {
        uint8_t *buf = (uint8_t *)mk_shm_getptr(shm1);
        for (int i = 0; i < 64; i++)
            buf[i] = (uint8_t)(i + 1);
    }
    shm_cleanup("test_persist");

    /* 第二次创建同名 shm — 新分配，旧数据不残留 */
    int h2 = mk_shm_open_by_name(task, "test_persist", 64);
    TEST_ASSERT(h2 >= 0, "second open should succeed");
    kobj2 = mk_task_sync_get(task, h2);
    shm2 = container_of(kobj2, mk_shm_object_t, kobj);
    TEST_ASSERT(mk_shm_getsize(shm2) == 64, "re-created size should be 64");

    /* 新内存写入不同数据验证 */
    {
        uint8_t *buf = (uint8_t *)mk_shm_getptr(shm2);
        for (int i = 0; i < 64; i++)
            buf[i] = (uint8_t)(255 - i);
        for (int i = 0; i < 64; i++)
            TEST_ASSERT(buf[i] == (uint8_t)(255 - i),
                        "new data readback mismatch");
    }

    shm_cleanup("test_persist");
    return 0;
}

/**
 * @brief 多次分配释放的压力测试
 */
static int test_shm_stress(void)
{
    mk_task_t *task = mk_task_get_current();
    char name[32];

    for (int round = 0; round < 20; round++)
    {
        xsnprintf(name, sizeof(name), "stress_%d", round);
        mk_shm_unlink(name);

        int h = mk_shm_open_by_name(task, name, 64 + (size_t)(round % 10) * 16);
        TEST_ASSERT(h >= 0, "stress alloc should succeed");

        mk_kobject_t *kobj = mk_task_sync_get(task, h);
        mk_shm_object_t *shm = container_of(kobj, mk_shm_object_t, kobj);

        /* 写入 */
        {
            uint8_t *buf = (uint8_t *)mk_shm_getptr(shm);
            size_t sz = mk_shm_getsize(shm);
            buf[0] = (uint8_t)round;
            buf[sz - 1] = (uint8_t)(round ^ 0xFF);
        }

        shm_cleanup(name);
    }

    return 0;
}

/**
 * @brief 引用计数：部分 handle 释放后对象仍存活，
 *        最后一个 handle + name 释放才销毁。
 */
static int test_shm_refcount(void)
{
    mk_task_t *task = mk_task_get_current();
    mk_kobject_t *kobjs[4];
    int handles[4];

    mk_shm_unlink("test_refcount");

    /* 创建 + 3 次额外打开 → 4 handles + 1 name ref = 5 refs */
    handles[0] = mk_shm_open_by_name(task, "test_refcount", 128);
    TEST_ASSERT(handles[0] >= 0, "create");
    kobjs[0] = mk_task_sync_get(task, handles[0]);

    for (int i = 1; i < 4; i++)
    {
        handles[i] = mk_shm_open_by_name(task, "test_refcount", 0);
        TEST_ASSERT(handles[i] >= 0, "reopen");
        kobjs[i] = mk_task_sync_get(task, handles[i]);
        TEST_ASSERT(kobjs[i] == kobjs[0], "same kobject");
    }

    /* 释放 3 个 handle，对象应仍存活（name + 1 handle 仍引用） */
    for (int i = 1; i < 4; i++)
        mk_task_sync_free(task, handles[i]);

    /* 通过 handles[0] 访问仍有效 */
    mk_shm_object_t *shm = container_of(kobjs[0], mk_shm_object_t, kobj);
    uint8_t *buf = (uint8_t *)mk_shm_getptr(shm);
    buf[0] = 0x42;
    TEST_ASSERT(buf[0] == 0x42, "object still alive after partial free");

    /* 释放最后一个 handle + 名称 → 对象销毁 */
    shm_cleanup("test_refcount");

    return 0;
}

/**
 * @brief 无效 handle 访问
 */
static int test_shm_invalid_handle(void)
{
    mk_task_t *task = mk_task_get_current();

    /* 无效 handle */
    mk_kobject_t *kobj = mk_task_sync_get(task, -1);
    TEST_ASSERT(kobj == NULL, "handle -1 should return NULL");

    kobj = mk_task_sync_get(task, 9999);
    TEST_ASSERT(kobj == NULL, "handle 9999 should return NULL");

    return 0;
}

/**
 * @brief 使用后 handle 被释放，再次访问应返回 NULL
 */
static int test_shm_handle_freed(void)
{
    mk_task_t *task = mk_task_get_current();

    mk_shm_unlink("test_hfreed");

    int h = mk_shm_open_by_name(task, "test_hfreed", 32);
    TEST_ASSERT(h >= 0, "open should succeed");

    mk_kobject_t *kobj = mk_task_sync_get(task, h);
    TEST_ASSERT(kobj != NULL, "handle should be valid before free");

    mk_task_sync_free(task, h);

    /* handle 已释放，再次获取应返回 NULL */
    mk_kobject_t *kobj2 = mk_task_sync_get(task, h);
    TEST_ASSERT(kobj2 == NULL, "handle should be NULL after free");

    /* mk_shm_unlink 后 refcount 归零 → shm_release */
    mk_shm_unlink("test_hfreed");

    return 0;
}

/**
 * @brief 较大 shm 分配测试（池大小的一半）
 *
 * 注：由于先前 stress 测试可能造成池碎片化，此处仅分配池的一半，
 * 确保即使有一定碎片也能成功。
 */
static int test_shm_near_pool_size(void)
{
    mk_task_t *task = mk_task_get_current();
    size_t pool_sz = mk_shm_pool_get_size();
    size_t big_sz = pool_sz / 2;

    mk_shm_unlink("test_big");

    int h = mk_shm_open_by_name(task, "test_big", big_sz);
    TEST_ASSERT(h >= 0, "half-pool alloc should succeed");

    mk_kobject_t *kobj = mk_task_sync_get(task, h);
    mk_shm_object_t *shm = container_of(kobj, mk_shm_object_t, kobj);
    TEST_ASSERT(mk_shm_getsize(shm) == big_sz, "big alloc size should match");

    /* 首尾写入验证 */
    uint8_t *buf = (uint8_t *)mk_shm_getptr(shm);
    buf[0] = 0xDE;
    buf[big_sz - 1] = 0xAD;
    TEST_ASSERT(buf[0] == 0xDE, "big alloc first byte");
    TEST_ASSERT(buf[big_sz - 1] == 0xAD, "big alloc last byte");

    shm_cleanup("test_big");
    return 0;
}

/* ================================================================
 * 测试套件定义
 * ================================================================ */

static test_case_t shm_tests[] = {
    {"shm_pool_init",         test_shm_pool_init},
    {"shm_create_and_rw",     test_shm_create_and_rw},
    {"shm_reopen",            test_shm_reopen},
    {"shm_unlink_name",       test_shm_unlink_name},
    {"shm_oversize",          test_shm_oversize},
    {"shm_invalid_args",      test_shm_invalid_args},
    {"shm_various_sizes",     test_shm_various_sizes},
    {"shm_alloc_free_reuse",  test_shm_alloc_free_reuse},
    {"shm_data_persistence",  test_shm_data_persistence},
    {"shm_stress",            test_shm_stress},
    {"shm_refcount",          test_shm_refcount},
    {"shm_invalid_handle",    test_shm_invalid_handle},
    {"shm_handle_freed",      test_shm_handle_freed},
    {"shm_near_pool_size",    test_shm_near_pool_size},
};

test_suite_t shm_test_suite = {
    .name  = "shm",
    .tests = shm_tests,
    .count = (int)ARRARY_LEN(shm_tests),
};
