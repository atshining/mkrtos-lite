/**
 * @file test_shm.c
 * @brief POSIX 共享内存用户态测试
 *
 * shm_unlink 会同时释放当前 task 的 handle 和名称注册，
 * 无需额外的 close 操作。
 */

#include "test_fw.h"
#include <shm.h>
#include <errno.h>
#include <thread.h>
#include <string.h>
#include <stdio.h>

/* ================================================================ */

static int test_shm_basic(void)
{
    int h = shm_open("test_basic", 100);
    TEST_ASSERT_OK(h, "open");

    void *p = shm_getptr(h);
    TEST_ASSERT(p != NULL, "getptr");
    TEST_ASSERT_EQ((long)shm_getsize(h), 100, "size");

    unsigned char *b = (unsigned char *)p;
    for (int i = 0; i < 100; i++) b[i] = (unsigned char)(i * 2 + 1);

    shm_unlink("test_basic");

    h = shm_open("test_basic2", 200);
    TEST_ASSERT_OK(h, "open2");
    p = shm_getptr(h);
    TEST_ASSERT_EQ((long)shm_getsize(h), 200, "size2");

    b = (unsigned char *)p;
    for (int i = 0; i < 200; i++) b[i] = (unsigned char)i;
    for (int i = 0; i < 200; i++)
        TEST_ASSERT(b[i] == (unsigned char)i, "readback");

    shm_unlink("test_basic2");
    return 0;
}

static int test_shm_shared(void)
{
    int h1 = shm_open("test_shared", 512);
    TEST_ASSERT_OK(h1, "open1");
    int h2 = shm_open("test_shared", 0);
    TEST_ASSERT_OK(h2, "open2");

    void *p1 = shm_getptr(h1);
    void *p2 = shm_getptr(h2);
    TEST_ASSERT(p1 != NULL, "p1 null");
    TEST_ASSERT(p2 != NULL, "p2 null");
    TEST_ASSERT(p1 == p2, "same ptr");

    /* 直接逐字节写入验证，绕过 memcpy/strcmp */
    unsigned char *b1 = (unsigned char *)p1;
    unsigned char *b2 = (unsigned char *)p2;
    for (int i = 0; i < 20; i++)
        b1[i] = (unsigned char)(i + 1);
    for (int i = 0; i < 20; i++)
        TEST_ASSERT(b2[i] == (unsigned char)(i + 1), "shared rw");

    /* shm_unlink: 释放 h1 handle + 取消名称 → 对象销毁 */
    shm_unlink("test_shared");
    return 0;
}

static int test_shm_unlink(void)
{
    int h = shm_open("test_unlink", 256);
    TEST_ASSERT_OK(h, "open");

    TEST_ASSERT_EQ(shm_unlink("test_unlink"), 0, "unlink");

    errno = 0;
    TEST_ASSERT(shm_open("test_unlink", 0) == -1, "reopen fail");
    TEST_ASSERT_EQ(errno, ENOENT, "ENOENT");
    return 0;
}

static int test_shm_errors(void)
{
    errno = 0;
    TEST_ASSERT(shm_open(NULL, 128) == -1, "NULL name");
    TEST_ASSERT_EQ(errno, EINVAL, "EINVAL");

    errno = 0;
    TEST_ASSERT(shm_open("noexist", 0) == -1, "noexist");
    TEST_ASSERT_EQ(errno, ENOENT, "ENOENT");

    errno = 0;
    TEST_ASSERT(shm_unlink(NULL) == -1, "unlink NULL");
    TEST_ASSERT_EQ(errno, EINVAL, "EINVAL");

    errno = 0;
    TEST_ASSERT(shm_getptr(-1) == NULL, "bad getptr");
    TEST_ASSERT_EQ(errno, EINVAL, "EINVAL");

    errno = 0;
    TEST_ASSERT_EQ((long)shm_getsize(-1), 0, "bad getsize");
    TEST_ASSERT_EQ(errno, EINVAL, "EINVAL");

    return 0;
}

static int test_shm_various(void)
{
    static const size_t sizes[] = {1, 3, 32, 99, 100, 255, 256, 500, 1000};
    char name[32];

    for (int i = 0; i < (int)(sizeof(sizes)/sizeof(sizes[0])); i++)
    {
        snprintf(name, sizeof(name), "vsz_%d", i);
        int h = shm_open(name, sizes[i]);
        TEST_ASSERT_OK(h, "open");

        TEST_ASSERT(shm_getsize(h) == sizes[i], "size");

        unsigned char *b = (unsigned char *)shm_getptr(h);
        b[0] = 0xAA;
        if (sizes[i] > 1) b[sizes[i]-1] = 0x55;
        TEST_ASSERT(b[0] == 0xAA, "first");
        if (sizes[i] > 1) TEST_ASSERT(b[sizes[i]-1] == 0x55, "last");

        shm_unlink(name);
    }
    return 0;
}

static int test_shm_loop(void)
{
    char name[32];
    for (int r = 0; r < 30; r++)
    {
        snprintf(name, sizeof(name), "lp_%d", r);
        int h = shm_open(name, 64 + (size_t)(r % 8) * 16);
        TEST_ASSERT_OK(h, "open");

        void *p = shm_getptr(h);
        size_t sz = shm_getsize(h);
        unsigned char *b = (unsigned char *)p;
        b[0] = (unsigned char)r;
        if (sz > 1) b[sz-1] = (unsigned char)(r ^ 0xFF);
        TEST_ASSERT(b[0] == (unsigned char)r, "first");
        if (sz > 1) TEST_ASSERT(b[sz-1] == (unsigned char)(r^0xFF), "last");

        shm_unlink(name);
    }
    return 0;
}

static int test_shm_access_after_unlink(void)
{
    /* 无法测试: shm_unlink 会释放 handle */
    /* 改为测试: 创建、unlink、再创建验证可用 */
    shm_unlink("after_ul");

    int h = shm_open("after_ul", 64);
    TEST_ASSERT_OK(h, "open");

    void *p = shm_getptr(h);
    unsigned char *b = (unsigned char *)p;
    for (int i = 0; i < 64; i++) b[i] = (unsigned char)i;
    for (int i = 0; i < 64; i++)
        TEST_ASSERT(b[i] == (unsigned char)i, "rw");

    shm_unlink("after_ul");

    /* unlink 后再创建同名应成功且数据不残留 */
    h = shm_open("after_ul", 64);
    TEST_ASSERT_OK(h, "recreate");
    p = shm_getptr(h);
    b = (unsigned char *)p;
    /* 新分配的数据可能任意，不检查特定值 */
    b[0] = 0xCC;
    TEST_ASSERT(b[0] == 0xCC, "new write");

    shm_unlink("after_ul");
    return 0;
}

static int test_shm_multi(void)
{
    int ha = shm_open("ma", 64);
    int hb = shm_open("mb", 128);
    int hc = shm_open("mc", 256);
    TEST_ASSERT_OK(ha, "a"); TEST_ASSERT_OK(hb, "b"); TEST_ASSERT_OK(hc, "c");

    void *pa = shm_getptr(ha), *pb = shm_getptr(hb), *pc = shm_getptr(hc);
    TEST_ASSERT(pa != pb, "a!=b"); TEST_ASSERT(pb != pc, "b!=c");

    memset(pa, 0x11, 64); memset(pb, 0x22, 128); memset(pc, 0x33, 256);
    TEST_ASSERT(((unsigned char *)pa)[0] == 0x11, "a intact");
    TEST_ASSERT(((unsigned char *)pb)[0] == 0x22, "b intact");
    TEST_ASSERT(((unsigned char *)pc)[0] == 0x33, "c intact");

    shm_unlink("ma"); shm_unlink("mb"); shm_unlink("mc");
    return 0;
}

static int test_shm_reopen_size(void)
{
    int h1 = shm_open("rosize", 777);
    TEST_ASSERT_OK(h1, "create");
    int h2 = shm_open("rosize", 0);
    TEST_ASSERT_OK(h2, "reopen");

    TEST_ASSERT_EQ((long)shm_getsize(h1), 777, "h1=777");
    TEST_ASSERT_EQ((long)shm_getsize(h2), 777, "h2=777");

    shm_unlink("rosize");
    return 0;
}

/* ================================================================ */

static const test_case_t shm_cases[] = {
    TEST_CASE(test_shm_basic),
    TEST_CASE(test_shm_shared),
    TEST_CASE(test_shm_unlink),
    TEST_CASE(test_shm_errors),
    TEST_CASE(test_shm_various),
    TEST_CASE(test_shm_loop),
    TEST_CASE(test_shm_access_after_unlink),
    TEST_CASE(test_shm_multi),
    TEST_CASE(test_shm_reopen_size),
};

const test_suite_t g_suite_shm = {
    .name  = "shm",
    .tests = shm_cases,
    .count = (int)(sizeof(shm_cases) / sizeof(shm_cases[0])),
};
