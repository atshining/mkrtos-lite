/**
 * @file strtol.c
 * @brief strtol/strtoul/strtoll/strtoull 简单实现
 *
 * musl 原版依赖复杂内部扫描框架 (intscan.h/shgetc.h/FILE),
 * 不适合嵌入式。此版本改编自项目内核实现，无外部依赖。
 */

#include <stdlib.h>
#include <ctype.h>
#include <limits.h>
#include <errno.h>

#define TOLOWER(x) ((x) | 0x20)
#define isxdigit_inline(c) (isdigit(c) || \
    ('a' <= (c) && (c) <= 'f') || ('A' <= (c) && (c) <= 'F'))

static unsigned long long __strtoull(const char *s, char **endp, int base,
                                      unsigned long long lim)
{
    unsigned long long result = 0;
    unsigned long long value;
    int neg = 0;

    /* skip leading whitespace */
    while (isspace(*s)) s++;

    /* optional sign */
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }

    /* auto-detect base */
    if (!base) {
        base = 10;
        if (*s == '0') {
            base = 8;
            s++;
            if (TOLOWER(*s) == 'x' && isxdigit_inline(s[1])) {
                s++;
                base = 16;
            }
        }
    } else if (base == 16) {
        if (s[0] == '0' && TOLOWER(s[1]) == 'x')
            s += 2;
    }

    while (isxdigit_inline(*s) &&
           (value = (unsigned long long)(isdigit(*s) ? *s - '0'
                          : TOLOWER(*s) - 'a' + 10)) < (unsigned long long)base)
    {
        /* check overflow */
        if (result > lim / base ||
            (result == lim / base && value > lim % base)) {
            errno = ERANGE;
            result = lim;
            /* skip remaining digits */
            while (isxdigit_inline(*s)) s++;
            goto done;
        }
        result = result * base + value;
        s++;
    }

done:
    if (endp) *endp = (char *)s;
    if (neg)
        return (unsigned long long)-(long long)result;
    return result;
}

unsigned long long strtoull(const char *__restrict s, char **__restrict p, int base)
{
    return __strtoull(s, p, base, ULLONG_MAX);
}

long long strtoll(const char *__restrict s, char **__restrict p, int base)
{
    return (long long)__strtoull(s, p, base,
                                  (unsigned long long)LLONG_MAX + 1);
}

unsigned long strtoul(const char *__restrict s, char **__restrict p, int base)
{
    unsigned long long r = __strtoull(s, p, base, ULONG_MAX);
    if (r > ULONG_MAX) {
        errno = ERANGE;
        return ULONG_MAX;
    }
    return (unsigned long)r;
}

long strtol(const char *__restrict s, char **__restrict p, int base)
{
    long long r = (long long)__strtoull(s, p, base,
                                        (unsigned long long)LONG_MAX + 1);
    if (r > LONG_MAX) {
        errno = ERANGE;
        return LONG_MAX;
    }
    if (r < LONG_MIN) {
        errno = ERANGE;
        return LONG_MIN;
    }
    return (long)r;
}
