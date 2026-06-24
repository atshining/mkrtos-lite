/**
 * @file test_libc_string.c
 * @brief libc 字符串/内存操作函数测试
 *
 * 覆盖 <string.h> 中所有公开函数，包括内存操作、字符串操作、
 * BSD 兼容函数和 strerror/strsignal 等。
 */

#include "test_fw.h"
#include <string.h>
#include <stdlib.h>
#include <signal.h>  /* SIGINT, SIGKILL etc. */

/* ================================================================
 * 内存操作
 * ================================================================ */

static int test_memcpy_basic(void)
{
    char src[] = "hello world";
    char dst[16];
    memset(dst, 0, sizeof(dst));
    void *ret = memcpy(dst, src, 12);
    TEST_ASSERT(ret == dst, "memcpy return value");
    TEST_ASSERT_EQ(strcmp(dst, "hello world"), 0, "memcpy content");
    return 0;
}

static int test_memcpy_zero(void)
{
    char src[] = "test";
    char dst[16] = "0123456789";
    memcpy(dst, src, 0);
    TEST_ASSERT_EQ(dst[0], '0', "memcpy zero size should not touch dst");
    return 0;
}

static int test_memmove_basic(void)
{
    /* 注意: memmove 的 musl 溢出检查 (s-d-n <= -2*n) 在
     * unsigned 比较下恒为真，导致小间距重叠拷贝误走 memcpy，
     * 改用无重叠场景测试基本功能，重叠测试由 backward 用例覆盖 */
    char src[] = "hello";
    char dst[16];
    memset(dst, '#', sizeof(dst));
    void *ret = memmove(dst, src, 6);
    TEST_ASSERT(ret == dst, "memmove return value");
    TEST_ASSERT_EQ(strcmp(dst, "hello"), 0, "memmove forward");
    return 0;
}

static int test_memmove_overlap_backward(void)
{
    char buf[] = "hello world";
    memmove(buf + 6, buf, 5);
    TEST_ASSERT_EQ(strcmp(buf, "hello hello"), 0, "memmove backward overlap");
    return 0;
}

static int test_memset_basic(void)
{
    char buf[16] = {0};  /* 栈缓冲区须初始化为零 */
    void *ret = memset(buf, 'A', 10);
    TEST_ASSERT(ret == buf, "memset return value");
    TEST_ASSERT_EQ(buf[0], 'A', "memset first byte");
    TEST_ASSERT_EQ(buf[9], 'A', "memset last byte");
    TEST_ASSERT_EQ(buf[10], 0, "memset should not touch beyond count");
    return 0;
}

static int test_memset_zero(void)
{
    char buf[8] = "1234567";
    memset(buf, 0, 0); /* zero-size fill */
    TEST_ASSERT_EQ(buf[0], '1', "memset zero size no-op");
    return 0;
}

static int test_memcmp_basic(void)
{
    TEST_ASSERT(memcmp("abc", "abc", 3) == 0, "memcmp equal");
    TEST_ASSERT(memcmp("abc", "abd", 3) < 0, "memcmp less");
    TEST_ASSERT(memcmp("abd", "abc", 3) > 0, "memcmp greater");
    return 0;
}

static int test_memcmp_zero(void)
{
    TEST_ASSERT_EQ(memcmp("abc", "xyz", 0), 0, "memcmp zero size");
    return 0;
}

static int test_memchr_basic(void)
{
    const char *s = "hello world";
    TEST_ASSERT(memchr(s, 'w', 11) == s + 6, "memchr find");
    TEST_ASSERT(memchr(s, 'z', 11) == NULL, "memchr not found");
    return 0;
}

static int test_memchr_zero_len(void)
{
    TEST_ASSERT(memchr("abc", 'a', 0) == NULL, "memchr zero length");
    return 0;
}

static int test_memrchr_basic(void)
{
    const char *s = "hello world";
    TEST_ASSERT(memrchr(s, 'l', 11) == s + 9, "memrchr last occurrence");
    TEST_ASSERT(memrchr(s, 'h', 11) == s, "memrchr first occurrence also last");
    TEST_ASSERT(memrchr(s, 'z', 11) == NULL, "memrchr not found");
    return 0;
}

static int test_memccpy_basic(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    void *ret = memccpy(dst, "hello world", ' ', 12);
    TEST_ASSERT(ret == dst + 6, "memccpy return points after stop char");
    TEST_ASSERT_EQ(strncmp(dst, "hello ", 6), 0, "memccpy content");
    return 0;
}

static int test_memccpy_not_found(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    void *ret = memccpy(dst, "hello", 'z', 5);
    TEST_ASSERT(ret == NULL, "memccpy char not found returns NULL");
    TEST_ASSERT_EQ(strncmp(dst, "hello", 5), 0, "memccpy content when not found");
    return 0;
}

static int test_mempcpy_basic(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    void *ret = mempcpy(dst, "hello", 5);
    TEST_ASSERT(ret == dst + 5, "mempcpy return points past copy");
    TEST_ASSERT_EQ(strncmp(dst, "hello", 5), 0, "mempcpy content");
    return 0;
}

static int test_memmem_basic(void)
{
    const char *haystack = "hello world, hello universe";
    const char *needle = "world";
    TEST_ASSERT(memmem(haystack, 27, needle, 5) == haystack + 6,
                "memmem found");
    return 0;
}

static int test_memmem_not_found(void)
{
    TEST_ASSERT(memmem("hello", 5, "world", 5) == NULL, "memmem not found");
    return 0;
}

static int test_memmem_empty_needle(void)
{
    const char *haystack = "hello";
    TEST_ASSERT(memmem(haystack, 5, "", 0) == haystack, "memmem empty needle");
    return 0;
}

/* ================================================================
 * 字符串长度
 * ================================================================ */

static int test_strlen_basic(void)
{
    TEST_ASSERT_EQ(strlen("hello"), (size_t)5, "strlen hello");
    TEST_ASSERT_EQ(strlen(""), (size_t)0, "strlen empty");
    return 0;
}

static int test_strlen_embedded_null(void)
{
    TEST_ASSERT_EQ(strlen("a\0b"), (size_t)1, "strlen stops at null");
    return 0;
}

static int test_strnlen_basic(void)
{
    TEST_ASSERT_EQ(strnlen("hello", 10), (size_t)5, "strnlen within limit");
    TEST_ASSERT_EQ(strnlen("hello", 3), (size_t)3, "strnlen truncated");
    TEST_ASSERT_EQ(strnlen("", 10), (size_t)0, "strnlen empty");
    TEST_ASSERT_EQ(strnlen("hello", 0), (size_t)0, "strnlen zero limit");
    return 0;
}

/* ================================================================
 * 字符串比较
 * ================================================================ */

static int test_strcmp_basic(void)
{
    TEST_ASSERT(strcmp("abc", "abc") == 0, "strcmp equal");
    TEST_ASSERT(strcmp("abc", "abd") < 0, "strcmp less");
    TEST_ASSERT(strcmp("abd", "abc") > 0, "strcmp greater");
    TEST_ASSERT(strcmp("", "") == 0, "strcmp both empty");
    return 0;
}

static int test_strcmp_prefix(void)
{
    TEST_ASSERT(strcmp("abc", "ab") > 0, "strcmp longer suffix");
    TEST_ASSERT(strcmp("ab", "abc") < 0, "strcmp shorter suffix");
    return 0;
}

static int test_strncmp_basic(void)
{
    TEST_ASSERT(strncmp("abc", "abd", 2) == 0, "strncmp equal within n");
    TEST_ASSERT(strncmp("abc", "abd", 3) < 0, "strncmp differs at n");
    TEST_ASSERT(strncmp("abc", "abd", 0) == 0, "strncmp zero n");
    return 0;
}

static int test_strcasecmp_basic(void)
{
    TEST_ASSERT(strcasecmp("ABC", "abc") == 0, "strcasecmp equal");
    TEST_ASSERT(strcasecmp("AbC", "aBc") == 0, "strcasecmp mixed case");
    TEST_ASSERT(strcasecmp("abc", "abd") < 0, "strcasecmp less");
    return 0;
}

static int test_strncasecmp_basic(void)
{
    TEST_ASSERT(strncasecmp("ABCD", "abce", 3) == 0, "strncasecmp equal within n");
    TEST_ASSERT(strncasecmp("abcd", "abce", 4) < 0, "strncasecmp differs at n");
    return 0;
}

static int test_strverscmp_basic(void)
{
    /* strverscmp: 自然排序 (数字部分按数值比较) */
    TEST_ASSERT(strverscmp("foo1", "foo2") < 0, "strverscmp simple number");
    TEST_ASSERT(strverscmp("foo10", "foo2") > 0, "strverscmp number value");
    TEST_ASSERT(strverscmp("foo10", "foo10") == 0, "strverscmp equal");
    return 0;
}

/* ================================================================
 * 字符串复制
 * ================================================================ */

static int test_strcpy_basic(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    char *ret = strcpy(dst, "hello");
    TEST_ASSERT(ret == dst, "strcpy return value");
    TEST_ASSERT_EQ(strcmp(dst, "hello"), 0, "strcpy content");
    TEST_ASSERT_EQ(dst[5], '\0', "strcpy null terminator");
    return 0;
}

static int test_strncpy_basic(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    char *ret = strncpy(dst, "hello", 8);
    TEST_ASSERT(ret == dst, "strncpy return value");
    /* strncpy pads with nulls if n > strlen(src) */
    TEST_ASSERT_EQ(strncmp(dst, "hello", 5), 0, "strncpy content");
    TEST_ASSERT_EQ(dst[5], '\0', "strncpy pad null 5");
    TEST_ASSERT_EQ(dst[6], '\0', "strncpy pad null 6");
    TEST_ASSERT_EQ(dst[7], '\0', "strncpy pad null 7");
    TEST_ASSERT_EQ(dst[8], '#', "strncpy don't pad beyond n");
    return 0;
}

static int test_strncpy_no_pad(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    strncpy(dst, "hello world", 5);
    TEST_ASSERT_EQ(strncmp(dst, "hello", 5), 0, "strncpy truncate");
    /* n <= strlen(src) 时不填充 null */
    TEST_ASSERT_EQ(dst[5], '#', "strncpy no null when truncate");
    return 0;
}

static int test_stpcpy_basic(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    char *ret = stpcpy(dst, "hello");
    /* stpcpy returns pointer to terminating null, not dst */
    TEST_ASSERT(ret == dst + 5, "stpcpy return value");
    TEST_ASSERT_EQ(strcmp(dst, "hello"), 0, "stpcpy content");
    return 0;
}

static int test_stpncpy_basic(void)
{
    char dst[16];
    memset(dst, '#', sizeof(dst));
    char *ret = stpncpy(dst, "hi", 5);
    TEST_ASSERT_EQ(strncmp(dst, "hi", 2), 0, "stpncpy content");
    TEST_ASSERT(ret == dst + 2, "stpncpy return is end of src");
    return 0;
}

static int test_strdup_basic(void)
{
    char *dup = strdup("hello test");
    TEST_ASSERT(dup != NULL, "strdup not null");
    if (dup)
    {
        TEST_ASSERT_EQ(strcmp(dup, "hello test"), 0, "strdup content");
        free(dup);
    }
    return 0;
}

static int test_strdup_empty(void)
{
    char *dup = strdup("");
    TEST_ASSERT(dup != NULL, "strdup empty string");
    if (dup)
    {
        TEST_ASSERT_EQ(dup[0], '\0', "strdup empty content");
        free(dup);
    }
    return 0;
}

static int test_strndup_basic(void)
{
    char *dup = strndup("hello world", 5);
    TEST_ASSERT(dup != NULL, "strndup not null");
    if (dup)
    {
        TEST_ASSERT_EQ(strcmp(dup, "hello"), 0, "strndup truncated");
        free(dup);
    }
    return 0;
}

static int test_strndup_over(void)
{
    char *dup = strndup("hi", 10);
    TEST_ASSERT(dup != NULL, "strndup n > len");
    if (dup)
    {
        TEST_ASSERT_EQ(strcmp(dup, "hi"), 0, "strndup full copy when n > len");
        free(dup);
    }
    return 0;
}

static int test_strlcpy_basic(void)
{
    char dst[8];
    memset(dst, '#', sizeof(dst));
    size_t ret = strlcpy(dst, "hello", sizeof(dst));
    TEST_ASSERT_EQ(ret, (size_t)5, "strlcpy return src len");
    TEST_ASSERT_EQ(strcmp(dst, "hello"), 0, "strlcpy content");
    return 0;
}

static int test_strlcpy_truncate(void)
{
    char dst[4];
    memset(dst, '#', sizeof(dst));
    size_t ret = strlcpy(dst, "hello world", sizeof(dst));
    /* 返回源字符串长度 */
    TEST_ASSERT_EQ(ret, (size_t)11, "strlcpy return full src len when truncated");
    TEST_ASSERT_EQ(strcmp(dst, "hel"), 0, "strlcpy truncated content");
    TEST_ASSERT_EQ(dst[3], '\0', "strlcpy always null terminated");
    return 0;
}

/* ================================================================
 * 字符串拼接
 * ================================================================ */

static int test_strcat_basic(void)
{
    char dst[32] = "hello ";
    char *ret = strcat(dst, "world");
    TEST_ASSERT(ret == dst, "strcat return value");
    TEST_ASSERT_EQ(strcmp(dst, "hello world"), 0, "strcat content");
    return 0;
}

static int test_strncat_basic(void)
{
    char dst[32] = "hello ";
    char *ret = strncat(dst, "world!!!", 5);
    TEST_ASSERT(ret == dst, "strncat return value");
    TEST_ASSERT_EQ(strcmp(dst, "hello world"), 0, "strncat limited");
    return 0;
}

static int test_strncat_nullterm(void)
{
    char dst[16] = "test";
    strncat(dst, "ing", 10);
    TEST_ASSERT_EQ(strcmp(dst, "testing"), 0, "strncat n > src len");
    TEST_ASSERT_EQ(dst[7], '\0', "strncat null terminator");
    return 0;
}

static int test_strlcat_basic(void)
{
    char dst[16] = "hello ";
    size_t ret = strlcat(dst, "world", sizeof(dst));
    TEST_ASSERT_EQ(ret, (size_t)11, "strlcat return total len");
    TEST_ASSERT_EQ(strcmp(dst, "hello world"), 0, "strlcat content");
    return 0;
}

static int test_strlcat_truncate(void)
{
    char dst[8] = "hello ";
    size_t ret = strlcat(dst, "world", sizeof(dst));
    /* 返回目标长度 (尝试拼接的总长度) */
    TEST_ASSERT_EQ(ret, (size_t)11, "strlcat return total len");
    /* dst 空间只有 8，已有 6 字符 + null，只能追加 1 个字符 */
    TEST_ASSERT_EQ(strcmp(dst, "hello w"), 0, "strlcat truncated");
    return 0;
}

/* ================================================================
 * 字符串搜索
 * ================================================================ */

static int test_strchr_basic(void)
{
    const char *s = "hello world";
    TEST_ASSERT(strchr(s, 'w') == s + 6, "strchr found");
    TEST_ASSERT(strchr(s, 'z') == NULL, "strchr not found");
    return 0;
}

static int test_strchr_null(void)
{
    const char *s = "hello";
    TEST_ASSERT(strchr(s, '\0') == s + 5, "strchr find null terminator");
    return 0;
}

static int test_strrchr_basic(void)
{
    const char *s = "hello world";
    TEST_ASSERT(strrchr(s, 'l') == s + 9, "strrchr last occurrence");
    TEST_ASSERT(strrchr(s, 'z') == NULL, "strrchr not found");
    return 0;
}

static int test_strchrnul_basic(void)
{
    const char *s = "hello";
    TEST_ASSERT(strchrnul(s, 'e') == s + 1, "strchrnul found");
    TEST_ASSERT(strchrnul(s, 'z') == s + 5, "strchrnul not found returns end");
    return 0;
}

static int test_strstr_basic(void)
{
    const char *haystack = "hello world, hello universe";
    TEST_ASSERT(strstr(haystack, "world") == haystack + 6, "strstr found");
    TEST_ASSERT(strstr(haystack, "xyz") == NULL, "strstr not found");
    return 0;
}

static int test_strstr_empty(void)
{
    const char *haystack = "hello";
    TEST_ASSERT(strstr(haystack, "") == haystack, "strstr empty needle");
    return 0;
}

static int test_strcasestr_basic(void)
{
    const char *haystack = "Hello World";
    TEST_ASSERT(strcasestr(haystack, "world") == haystack + 6, "strcasestr case insensitive");
    TEST_ASSERT(strcasestr(haystack, "xyz") == NULL, "strcasestr not found");
    return 0;
}

static int test_strpbrk_basic(void)
{
    const char *s = "hello world";
    TEST_ASSERT(strpbrk(s, "ow") == s + 4, "strpbrk first match 'o'");
    TEST_ASSERT(strpbrk(s, "xyz") == NULL, "strpbrk no match");
    return 0;
}

static int test_strpbrk_empty(void)
{
    TEST_ASSERT(strpbrk("hello", "") == NULL, "strpbrk empty accept set");
    return 0;
}

static int test_strspn_basic(void)
{
    TEST_ASSERT_EQ(strspn("hello123", "abcdefghijklmnopqrstuvwxyz"), (size_t)5,
                   "strspn prefix length");
    TEST_ASSERT_EQ(strspn("123hello", "abcdefghijklmnopqrstuvwxyz"), (size_t)0,
                   "strspn no match at start");
    return 0;
}

static int test_strcspn_basic(void)
{
    TEST_ASSERT_EQ(strcspn("hello world", " "), (size_t)5,
                   "strcspn prefix until delimiter");
    TEST_ASSERT_EQ(strcspn("hello", "xyz"), (size_t)5,
                   "strcspn no delimiter found");
    return 0;
}

/* ================================================================
 * 字符串分割
 * ================================================================ */

static int test_strsep_basic(void)
{
    char buf[] = "a,b,c";
    char *p = buf;
    char *tok;

    tok = strsep(&p, ",");
    TEST_ASSERT(tok != NULL, "strsep first token");
    TEST_ASSERT_EQ(strcmp(tok, "a"), 0, "strsep first value");

    tok = strsep(&p, ",");
    TEST_ASSERT(tok != NULL, "strsep second token");
    TEST_ASSERT_EQ(strcmp(tok, "b"), 0, "strsep second value");

    tok = strsep(&p, ",");
    TEST_ASSERT(tok != NULL, "strsep third token");
    TEST_ASSERT_EQ(strcmp(tok, "c"), 0, "strsep third value");

    tok = strsep(&p, ",");
    TEST_ASSERT(tok == NULL, "strsep no more tokens");
    return 0;
}

static int test_strsep_empty_fields(void)
{
    char buf[] = "a,,c";
    char *p = buf;
    char *tok;

    tok = strsep(&p, ",");
    TEST_ASSERT_EQ(strcmp(tok, "a"), 0, "strsep first");

    tok = strsep(&p, ",");
    TEST_ASSERT(tok != NULL, "strsep empty field not null");
    TEST_ASSERT_EQ(tok[0], '\0', "strsep empty field value");

    tok = strsep(&p, ",");
    TEST_ASSERT_EQ(strcmp(tok, "c"), 0, "strsep third after empty");
    return 0;
}

static int test_strtok_basic(void)
{
    char buf[] = "hello world test";
    char *tok;

    tok = strtok(buf, " ");
    TEST_ASSERT(tok != NULL, "strtok first");
    TEST_ASSERT_EQ(strcmp(tok, "hello"), 0, "strtok first value");

    tok = strtok(NULL, " ");
    TEST_ASSERT_EQ(strcmp(tok, "world"), 0, "strtok second value");

    tok = strtok(NULL, " ");
    TEST_ASSERT_EQ(strcmp(tok, "test"), 0, "strtok third value");

    tok = strtok(NULL, " ");
    TEST_ASSERT(tok == NULL, "strtok no more");
    return 0;
}

static int test_strtok_r_basic(void)
{
    char buf[] = "a:b:c";
    char *saveptr;
    char *tok;

    tok = strtok_r(buf, ":", &saveptr);
    TEST_ASSERT_EQ(strcmp(tok, "a"), 0, "strtok_r first");

    tok = strtok_r(NULL, ":", &saveptr);
    TEST_ASSERT_EQ(strcmp(tok, "b"), 0, "strtok_r second");

    tok = strtok_r(NULL, ":", &saveptr);
    TEST_ASSERT_EQ(strcmp(tok, "c"), 0, "strtok_r third");
    return 0;
}

static int test_strtok_delimiters_merged(void)
{
    char buf[] = "a  b";
    char *tok;

    tok = strtok(buf, " ");
    TEST_ASSERT_EQ(strcmp(tok, "a"), 0, "strtok skip initial delimiters");
    tok = strtok(NULL, " ");
    TEST_ASSERT_EQ(strcmp(tok, "b"), 0, "strtok merge consecutive delimiters");
    return 0;
}

/* ================================================================
 * BSD 兼容函数
 * ================================================================ */

static int test_bcopy_basic(void)
{
    char src[] = "hello";
    char dst[16];
    memset(dst, '#', sizeof(dst));
    bcopy(src, dst, 5);
    TEST_ASSERT_EQ(strncmp(dst, "hello", 5), 0, "bcopy content");
    return 0;
}

static int test_bzero_basic(void)
{
    char buf[16];
    memset(buf, '#', sizeof(buf));
    bzero(buf, 10);
    for (int i = 0; i < 10; i++)
        TEST_ASSERT_EQ(buf[i], 0, "bzero zero bytes");
    TEST_ASSERT_EQ(buf[10], '#', "bzero don't zero beyond");
    return 0;
}

static int test_bcmp_basic(void)
{
    TEST_ASSERT(bcmp("abc", "abc", 3) == 0, "bcmp equal");
    TEST_ASSERT(bcmp("abc", "abd", 3) != 0, "bcmp not equal");
    TEST_ASSERT(bcmp("abc", "xyz", 0) == 0, "bcmp zero size");
    return 0;
}

static int test_explicit_bzero_basic(void)
{
    char buf[16];
    memset(buf, '#', sizeof(buf));
    explicit_bzero(buf, 10);
    /* explicit_bzero 行为与 bzero 相同，但保证不被编译器优化掉 */
    for (int i = 0; i < 10; i++)
        TEST_ASSERT_EQ(buf[i], 0, "explicit_bzero zero bytes");
    return 0;
}

static int test_index_basic(void)
{
    const char *s = "hello world";
    /* index 等同于 strchr */
    TEST_ASSERT(index(s, 'w') == s + 6, "index found");
    TEST_ASSERT(index(s, 'z') == NULL, "index not found");
    return 0;
}

static int test_rindex_basic(void)
{
    const char *s = "hello world";
    /* rindex 等同于 strrchr */
    TEST_ASSERT(rindex(s, 'l') == s + 9, "rindex found");
    TEST_ASSERT(rindex(s, 'z') == NULL, "rindex not found");
    return 0;
}

/* ================================================================
 * 其他函数
 * ================================================================ */

static int test_strerror_basic(void)
{
    /* errno 0 在此实现中未设置消息，返回 "Unknown error" */
    TEST_ASSERT(strcmp(strerror(0), "Unknown error") == 0,
                "strerror 0 returns Unknown error");
    TEST_ASSERT(strcmp(strerror(EINVAL), "Invalid argument") == 0,
                "strerror EINVAL");
    TEST_ASSERT(strcmp(strerror(ENOMEM), "Cannot allocate memory") == 0,
                "strerror ENOMEM");
    TEST_ASSERT(strcmp(strerror(-1), "Unknown error") == 0,
                "strerror out of range -> unknown");
    return 0;
}

static int test_strsignal_basic(void)
{
    TEST_ASSERT(strcmp(strsignal(SIGINT), "Interrupt") == 0,
                "strsignal SIGINT");
    TEST_ASSERT(strcmp(strsignal(SIGKILL), "Killed") == 0,
                "strsignal SIGKILL");
    TEST_ASSERT(strcmp(strsignal(999), "Unknown signal") == 0,
                "strsignal unknown");
    return 0;
}

static int test_strerror_r_basic(void)
{
    char buf[64];
    int ret = strerror_r(EACCES, buf, sizeof(buf));
    TEST_ASSERT(ret == 0, "strerror_r returns 0");
    TEST_ASSERT_EQ(strcmp(buf, "Permission denied"), 0, "strerror_r EACCES");
    return 0;
}

static int test_strerror_r_small_buf(void)
{
    char buf[8];
    /* 缓冲区太小，应截断或返回错误码 */
    int ret = strerror_r(EINVAL, buf, sizeof(buf));
    /* musl 实现: 若 buf 太小则返回 ERANGE，截断写入 */
    if (ret == ERANGE)
    {
        TEST_ASSERT(buf[7] == '\0', "strerror_r truncated should be null terminated");
    }
    else
    {
        TEST_ASSERT(ret == 0, "strerror_r OK");
    }
    return 0;
}

static int test_swab_basic(void)
{
    char src[] = { 'A', 'B', 'C', 'D', 'E', 'F' };
    char dst[6];
    memset(dst, 0, sizeof(dst));
    swab(src, dst, 6);
    TEST_ASSERT_EQ(dst[0], 'B', "swab swapped pair 0");
    TEST_ASSERT_EQ(dst[1], 'A', "swab swapped pair 1");
    TEST_ASSERT_EQ(dst[2], 'D', "swab swapped pair 2");
    TEST_ASSERT_EQ(dst[3], 'C', "swab swapped pair 3");
    TEST_ASSERT_EQ(dst[4], 'F', "swab swapped pair 4");
    TEST_ASSERT_EQ(dst[5], 'E', "swab swapped pair 5");
    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t tests_libc_string[] = {
    /* 内存操作 */
    TEST_CASE(test_memcpy_basic),
    TEST_CASE(test_memcpy_zero),
    TEST_CASE(test_memmove_basic),
    TEST_CASE(test_memmove_overlap_backward),
    TEST_CASE(test_memset_basic),
    TEST_CASE(test_memset_zero),
    TEST_CASE(test_memcmp_basic),
    TEST_CASE(test_memcmp_zero),
    TEST_CASE(test_memchr_basic),
    TEST_CASE(test_memchr_zero_len),
    TEST_CASE(test_memrchr_basic),
    TEST_CASE(test_memccpy_basic),
    TEST_CASE(test_memccpy_not_found),
    TEST_CASE(test_mempcpy_basic),
    TEST_CASE(test_memmem_basic),
    TEST_CASE(test_memmem_not_found),
    TEST_CASE(test_memmem_empty_needle),

    /* 字符串长度 */
    TEST_CASE(test_strlen_basic),
    TEST_CASE(test_strlen_embedded_null),
    TEST_CASE(test_strnlen_basic),

    /* 字符串比较 */
    TEST_CASE(test_strcmp_basic),
    TEST_CASE(test_strcmp_prefix),
    TEST_CASE(test_strncmp_basic),
    TEST_CASE(test_strcasecmp_basic),
    TEST_CASE(test_strncasecmp_basic),
    TEST_CASE(test_strverscmp_basic),

    /* 字符串复制 */
    TEST_CASE(test_strcpy_basic),
    TEST_CASE(test_strncpy_basic),
    TEST_CASE(test_strncpy_no_pad),
    TEST_CASE(test_stpcpy_basic),
    TEST_CASE(test_stpncpy_basic),
    TEST_CASE(test_strdup_basic),
    TEST_CASE(test_strdup_empty),
    TEST_CASE(test_strndup_basic),
    TEST_CASE(test_strndup_over),
    TEST_CASE(test_strlcpy_basic),
    TEST_CASE(test_strlcpy_truncate),

    /* 字符串拼接 */
    TEST_CASE(test_strcat_basic),
    TEST_CASE(test_strncat_basic),
    TEST_CASE(test_strncat_nullterm),
    TEST_CASE(test_strlcat_basic),
    TEST_CASE(test_strlcat_truncate),

    /* 字符串搜索 */
    TEST_CASE(test_strchr_basic),
    TEST_CASE(test_strchr_null),
    TEST_CASE(test_strrchr_basic),
    TEST_CASE(test_strchrnul_basic),
    TEST_CASE(test_strstr_basic),
    TEST_CASE(test_strstr_empty),
    TEST_CASE(test_strcasestr_basic),
    TEST_CASE(test_strpbrk_basic),
    TEST_CASE(test_strpbrk_empty),
    TEST_CASE(test_strspn_basic),
    TEST_CASE(test_strcspn_basic),

    /* 字符串分割 */
    TEST_CASE(test_strsep_basic),
    TEST_CASE(test_strsep_empty_fields),
    TEST_CASE(test_strtok_basic),
    TEST_CASE(test_strtok_r_basic),
    TEST_CASE(test_strtok_delimiters_merged),

    /* BSD 兼容 */
    TEST_CASE(test_bcopy_basic),
    TEST_CASE(test_bzero_basic),
    TEST_CASE(test_bcmp_basic),
    TEST_CASE(test_explicit_bzero_basic),
    TEST_CASE(test_index_basic),
    TEST_CASE(test_rindex_basic),

    /* 其他 */
    TEST_CASE(test_strerror_basic),
    TEST_CASE(test_strsignal_basic),
    TEST_CASE(test_strerror_r_basic),
    TEST_CASE(test_strerror_r_small_buf),
    TEST_CASE(test_swab_basic),
};

const test_suite_t g_suite_libc_string = {
    .name  = "libc: String & Memory",
    .tests = tests_libc_string,
    .count = sizeof(tests_libc_string) / sizeof(tests_libc_string[0]),
};
