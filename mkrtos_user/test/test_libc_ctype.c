/**
 * @file test_libc_ctype.c
 * @brief libc 字符分类与转换函数测试
 *
 * 覆盖 <ctype.h> 中所有 is* / to* 函数。
 * 对每个函数测试明确为真和为假的字符，以及 EOFEOF 边界。
 */

#include "test_fw.h"
#include <ctype.h>
#include <stdio.h>   /* EOF */

/* ================================================================
 * isalnum — 字母或数字
 * ================================================================ */

static int test_isalnum_basic(void)
{
    TEST_ASSERT(isalnum('a'), "isalnum 'a'");
    TEST_ASSERT(isalnum('Z'), "isalnum 'Z'");
    TEST_ASSERT(isalnum('0'), "isalnum '0'");
    TEST_ASSERT(isalnum('9'), "isalnum '9'");
    TEST_ASSERT(!isalnum(' '), "isalnum ' ' false");
    TEST_ASSERT(!isalnum('.'), "isalnum '.' false");
    TEST_ASSERT(!isalnum('\n'), "isalnum '\\n' false");
    return 0;
}

static int test_isalnum_eof(void)
{
    TEST_ASSERT(!isalnum(EOF), "isalnum EOF false");
    return 0;
}

/* ================================================================
 * isalpha — 字母
 * ================================================================ */

static int test_isalpha_basic(void)
{
    TEST_ASSERT(isalpha('a'), "isalpha 'a'");
    TEST_ASSERT(isalpha('Z'), "isalpha 'Z'");
    TEST_ASSERT(!isalpha('0'), "isalpha '0' false");
    TEST_ASSERT(!isalpha(' '), "isalpha ' ' false");
    return 0;
}

static int test_isalpha_eof(void)
{
    TEST_ASSERT(!isalpha(EOF), "isalpha EOF false");
    return 0;
}

/* ================================================================
 * isblank — 空格或制表符
 * ================================================================ */

static int test_isblank_basic(void)
{
    TEST_ASSERT(isblank(' '), "isblank ' '");
    TEST_ASSERT(isblank('\t'), "isblank '\\t'");
    TEST_ASSERT(!isblank('a'), "isblank 'a' false");
    TEST_ASSERT(!isblank('\n'), "isblank '\\n' false");
    return 0;
}

/* ================================================================
 * iscntrl — 控制字符
 * ================================================================ */

static int test_iscntrl_basic(void)
{
    TEST_ASSERT(iscntrl('\0'), "iscntrl '\\0'");
    TEST_ASSERT(iscntrl('\n'), "iscntrl '\\n'");
    TEST_ASSERT(iscntrl(0x1F),  "iscntrl 0x1F (US)");
    TEST_ASSERT(iscntrl(0x7F),  "iscntrl 0x7F (DEL)");
    TEST_ASSERT(!iscntrl(' '), "iscntrl ' ' false");
    TEST_ASSERT(!iscntrl('a'), "iscntrl 'a' false");
    return 0;
}

/* ================================================================
 * isdigit — 十进制数字
 * ================================================================ */

static int test_isdigit_basic(void)
{
    TEST_ASSERT(isdigit('0'), "isdigit '0'");
    TEST_ASSERT(isdigit('5'), "isdigit '5'");
    TEST_ASSERT(isdigit('9'), "isdigit '9'");
    TEST_ASSERT(!isdigit('a'), "isdigit 'a' false");
    TEST_ASSERT(!isdigit(' '), "isdigit ' ' false");
    return 0;
}

static int test_isdigit_eof(void)
{
    TEST_ASSERT(!isdigit(EOF), "isdigit EOF false");
    return 0;
}

/* ================================================================
 * isgraph — 可见字符 (不含空格)
 * ================================================================ */

static int test_isgraph_basic(void)
{
    TEST_ASSERT(isgraph('a'),  "isgraph 'a'");
    TEST_ASSERT(isgraph('1'),  "isgraph '1'");
    TEST_ASSERT(isgraph('!'),  "isgraph '!'");
    TEST_ASSERT(!isgraph(' '), "isgraph ' ' false");
    TEST_ASSERT(!isgraph('\n'), "isgraph '\\n' false");
    TEST_ASSERT(!isgraph('\0'), "isgraph '\\0' false");
    return 0;
}

/* ================================================================
 * islower — 小写字母
 * ================================================================ */

static int test_islower_basic(void)
{
    TEST_ASSERT(islower('a'),  "islower 'a'");
    TEST_ASSERT(islower('z'),  "islower 'z'");
    TEST_ASSERT(!islower('A'), "islower 'A' false");
    TEST_ASSERT(!islower('0'), "islower '0' false");
    return 0;
}

/* ================================================================
 * isprint — 可打印字符 (含空格)
 * ================================================================ */

static int test_isprint_basic(void)
{
    TEST_ASSERT(isprint('a'),  "isprint 'a'");
    TEST_ASSERT(isprint(' '),  "isprint ' ' true (space is printable)");
    TEST_ASSERT(!isprint('\n'), "isprint '\\n' false");
    TEST_ASSERT(!isprint('\0'), "isprint '\\0' false");
    return 0;
}

/* ================================================================
 * ispunct — 标点符号
 * ================================================================ */

static int test_ispunct_basic(void)
{
    TEST_ASSERT(ispunct('!'),  "ispunct '!'");
    TEST_ASSERT(ispunct('.'),  "ispunct '.'");
    TEST_ASSERT(ispunct(','),  "ispunct ','");
    TEST_ASSERT(!ispunct('a'), "ispunct 'a' false");
    TEST_ASSERT(!ispunct('1'), "ispunct '1' false");
    TEST_ASSERT(!ispunct(' '), "ispunct ' ' false");
    return 0;
}

/* ================================================================
 * isspace — 空白字符
 * ================================================================ */

static int test_isspace_basic(void)
{
    TEST_ASSERT(isspace(' '),  "isspace ' '");
    TEST_ASSERT(isspace('\t'), "isspace '\\t'");
    TEST_ASSERT(isspace('\n'), "isspace '\\n'");
    TEST_ASSERT(isspace('\r'), "isspace '\\r'");
    TEST_ASSERT(isspace('\v'), "isspace '\\v'");
    TEST_ASSERT(isspace('\f'), "isspace '\\f'");
    TEST_ASSERT(!isspace('a'), "isspace 'a' false");
    return 0;
}

/* ================================================================
 * isupper — 大写字母
 * ================================================================ */

static int test_isupper_basic(void)
{
    TEST_ASSERT(isupper('A'),  "isupper 'A'");
    TEST_ASSERT(isupper('Z'),  "isupper 'Z'");
    TEST_ASSERT(!isupper('a'), "isupper 'a' false");
    TEST_ASSERT(!isupper('0'), "isupper '0' false");
    return 0;
}

/* ================================================================
 * isxdigit — 十六进制数字
 * ================================================================ */

static int test_isxdigit_basic(void)
{
    TEST_ASSERT(isxdigit('0'), "isxdigit '0'");
    TEST_ASSERT(isxdigit('9'), "isxdigit '9'");
    TEST_ASSERT(isxdigit('a'), "isxdigit 'a'");
    TEST_ASSERT(isxdigit('f'), "isxdigit 'f'");
    TEST_ASSERT(isxdigit('A'), "isxdigit 'A'");
    TEST_ASSERT(isxdigit('F'), "isxdigit 'F'");
    TEST_ASSERT(!isxdigit('g'), "isxdigit 'g' false");
    TEST_ASSERT(!isxdigit(' '), "isxdigit ' ' false");
    return 0;
}

/* ================================================================
 * isascii — 7-bit ASCII
 * ================================================================ */

static int test_isascii_basic(void)
{
    TEST_ASSERT(isascii('a'), "isascii 'a'");
    TEST_ASSERT(isascii(0),   "isascii 0");
    TEST_ASSERT(isascii(127), "isascii 127");
    TEST_ASSERT(!isascii(128), "isascii 128 false");
    TEST_ASSERT(!isascii(255), "isascii 255 false");
    return 0;
}

/* ================================================================
 * toupper / tolower — 大小写转换
 * ================================================================ */

static int test_toupper_basic(void)
{
    TEST_ASSERT_EQ(toupper('a'), 'A', "toupper 'a' -> 'A'");
    TEST_ASSERT_EQ(toupper('z'), 'Z', "toupper 'z' -> 'Z'");
    TEST_ASSERT_EQ(toupper('A'), 'A', "toupper 'A' unchanged");
    TEST_ASSERT_EQ(toupper('0'), '0', "toupper '0' unchanged");
    TEST_ASSERT_EQ(toupper(EOF), EOF, "toupper EOF unchanged");
    return 0;
}

static int test_tolower_basic(void)
{
    TEST_ASSERT_EQ(tolower('A'), 'a', "tolower 'A' -> 'a'");
    TEST_ASSERT_EQ(tolower('Z'), 'z', "tolower 'Z' -> 'z'");
    TEST_ASSERT_EQ(tolower('a'), 'a', "tolower 'a' unchanged");
    TEST_ASSERT_EQ(tolower('9'), '9', "tolower '9' unchanged");
    TEST_ASSERT_EQ(tolower(EOF), EOF, "tolower EOF unchanged");
    return 0;
}

/* ================================================================
 * toascii — 转换为 7-bit ASCII
 * ================================================================ */

static int test_toascii_basic(void)
{
    TEST_ASSERT_EQ(toascii('a'), 'a', "toascii 'a' unchanged");
    TEST_ASSERT_EQ(toascii(0x80), 0, "toascii 0x80 -> 0");
    TEST_ASSERT_EQ(toascii(0xFF), 0x7F, "toascii 0xFF -> 0x7F");
    TEST_ASSERT_EQ(toascii('A' | 0x80), 'A', "toascii high bit stripped");
    return 0;
}

/* ================================================================
 * 跨函数一致性验证
 * ================================================================ */

/**
 * @brief 验证分类函数之间的一致性
 *
 * isalnum == isalpha || isdigit
 * isprint == isgraph || isspace (space only, not all whitespace)
 * 等等
 */
static int test_ctype_consistency(void)
{
    int c;

    /* 对所有 ASCII 字符验证 isalnum == isalpha || isdigit */
    for (c = 0; c < 128; c++)
    {
        int expected = isalpha(c) || isdigit(c);
        TEST_ASSERT_FMT(isalnum(c) == expected,
                        "isalnum consistency at %d", c);
    }

    /* 验证 tolower/toupper 往返: uppercase 不丢信息 */
    for (c = 'A'; c <= 'Z'; c++)
        TEST_ASSERT_FMT(tolower(c) == (c + ('a' - 'A')),
                        "tolower mapping at %d", c);

    for (c = 'a'; c <= 'z'; c++)
        TEST_ASSERT_FMT(toupper(c) == (c - ('a' - 'A')),
                        "toupper mapping at %d", c);

    return 0;
}

/* ================================================================
 * 测试套件
 * ================================================================ */

static const test_case_t tests_libc_ctype[] = {
    TEST_CASE(test_isalnum_basic),
    TEST_CASE(test_isalnum_eof),
    TEST_CASE(test_isalpha_basic),
    TEST_CASE(test_isalpha_eof),
    TEST_CASE(test_isblank_basic),
    TEST_CASE(test_iscntrl_basic),
    TEST_CASE(test_isdigit_basic),
    TEST_CASE(test_isdigit_eof),
    TEST_CASE(test_isgraph_basic),
    TEST_CASE(test_islower_basic),
    TEST_CASE(test_isprint_basic),
    TEST_CASE(test_ispunct_basic),
    TEST_CASE(test_isspace_basic),
    TEST_CASE(test_isupper_basic),
    TEST_CASE(test_isxdigit_basic),
    TEST_CASE(test_isascii_basic),
    TEST_CASE(test_toupper_basic),
    TEST_CASE(test_tolower_basic),
    TEST_CASE(test_toascii_basic),
    TEST_CASE(test_ctype_consistency),
};

const test_suite_t g_suite_libc_ctype = {
    .name  = "libc: Ctype",
    .tests = tests_libc_ctype,
    .count = sizeof(tests_libc_ctype) / sizeof(tests_libc_ctype[0]),
};
