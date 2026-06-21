/**
 * @file printf.c
 * @brief 用户态 printf/sprintf/snprintf/puts 实现
 *
 * 格式化引擎移植自 ChaN xprintf (BSD-like license)，适配为用户态：
 *  - 去除浮点、long long、输入、dump 支持，精简代码体积
 *  - 输出通过 write(1, ...) 写入 stdout (内核预打开的 /dev/uart0)
 *  - \n 自动转换为 \r\n
 *  - 预留 __printf_lock/__printf_unlock 接口供未来多线程扩展
 */

#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <stddef.h>

/* ================================================================
 * 配置
 * ================================================================ */

#define XF_CRLF       1   /* \n -> \r\n */
#define SZB_OUTPUT    32   /* 数字转换缓冲区大小 */
#define PRINTF_BUF_SIZE 128  /* printf 输出缓冲区 */

/* ================================================================
 * 多线程安全预留接口
 *
 * 当前为弱符号空实现，多线程环境下可链接加锁版本覆盖。
 * ================================================================ */

__attribute__((weak))
void __printf_lock(void) { }

__attribute__((weak))
void __printf_unlock(void) { }

/* ================================================================
 * 内部状态
 * ================================================================ */

static char *strptr;            /* sprintf/snprintf 目标缓冲区 */
static size_t strptr_left;      /* snprintf 剩余空间 (0 表示无空间) */
static int strptr_limited;      /* 是否启用长度限制 (snprintf) */

/* ================================================================
 * 字符输出
 * ================================================================ */

/**
 * @brief 输出一个字符到当前目标 (fd 或内存)
 */
static void __putc(int chr)
{
    if (XF_CRLF && chr == '\n')
        __putc('\r');

    if (strptr)
    {
        /* 内存模式 (sprintf / snprintf) */
        if (strptr_limited)
        {
            if (strptr_left > 0)
            {
                *strptr++ = (char)chr;
                strptr_left--;
            }
            /* 空间不足时静默丢弃 */
        }
        else
        {
            /* xsprintf 无限制模式 */
            *strptr++ = (char)chr;
        }
    }
    else
    {
        /* 设备模式 — 由外层的缓冲+write 处理，这里不应被调用 */
        /* 如果被调用，说明 printf 的缓冲逻辑有问题 */
    }
}

/* ================================================================
 * 格式化引擎 (移植自 ChaN xprintf)
 * ================================================================ */

static void xvfprintf(
    const char *fmt, /* 格式化字符串 */
    va_list arp      /* 参数列表 */
)
{
    unsigned int r, i, j, w, f;
    int n, prec;
    char str[SZB_OUTPUT], c, d, *p, pad;
    long v;
    unsigned long uv;

    for (;;)
    {
        c = *fmt++; /* 获取一个格式化字符 */
        if (!c)
            break; /* 格式字符串结束 */
        if (c != '%')
        {
            __putc(c);
            continue;
        }
        f = w = 0;
        pad = ' ';
        prec = -1;
        c = *fmt++;

        /* 标志: '0' 填充 */
        if (c == '0')
        {
            pad = '0';
            c = *fmt++;
        }
        else if (c == '-')
        {
            /* 标志: 左对齐 */
            f = 2;
            c = *fmt++;
        }

        /* 宽度 */
        if (c == '*')
        {
            n = va_arg(arp, int);
            if (n < 0)
            {
                n = -n;
                f = 2;
            }
            w = n;
            c = *fmt++;
        }
        else
        {
            while (c >= '0' && c <= '9')
            {
                w = w * 10 + c - '0';
                c = *fmt++;
            }
        }

        /* 精度 */
        if (c == '.')
        {
            c = *fmt++;
            if (c == '*')
            {
                prec = va_arg(arp, int);
                c = *fmt++;
            }
            else
            {
                prec = 0;
                while (c >= '0' && c <= '9')
                {
                    prec = prec * 10 + c - '0';
                    c = *fmt++;
                }
            }
        }

        /* 长度前缀: 'l' */
        if (c == 'l')
        {
            f |= 4;
            c = *fmt++;
        }

        if (!c)
            break;

        switch (c)
        {
        case 'b': /* 二进制 */
            r = 2;
            break;
        case 'o': /* 八进制 */
            r = 8;
            break;
        case 'd': /* 有符号十进制 */
        case 'u': /* 无符号十进制 */
            r = 10;
            break;
        case 'x': /* 十六进制 (小写) */
        case 'X': /* 十六进制 (大写) */
            r = 16;
            break;
        case 'c': /* 字符 */
            __putc((char)va_arg(arp, int));
            continue;
        case 's': /* 字符串 */
            p = va_arg(arp, char *);
            if (!p)
                p = "(null)";
            j = strlen(p);
            if (prec >= 0 && j > (unsigned int)prec)
                j = (unsigned int)prec;
            for (; !(f & 2) && j < w; j++)
                __putc(pad);
            for (i = 0; i < j && *p; i++)
                __putc(*p++);
            while (j++ < w)
                __putc(' ');
            continue;
        case 'p': /* 指针 (等同于 0x%08lx) */
            w = sizeof(void *) * 2 + 2; /* 默认宽度 */
            f |= 1; /* 前缀 0x */
            pad = '0';
            r = 16;
            c = 'x';
            break;
        default: /* 未知类型，原样输出 */
            __putc(c);
            continue;
        }

        /* 获取整数参数并转换为数字字符串 */
        if (f & 4)
        {
            /* long 参数 */
            v = va_arg(arp, long);
        }
        else
        {
            /* int/short/char 参数 */
            if (c == 'd')
                v = (long)va_arg(arp, int);
            else
                v = (long)va_arg(arp, unsigned int);
        }

        if (c == 'd' && v < 0)
        {
            v = -v;
            f |= 8; /* 负号标志 */
        }

        i = 0;
        uv = (unsigned long)v;
        do
        {
            d = (char)(uv % r);
            uv /= r;
            if (d > 9)
                d += (c == 'x') ? 0x27 : 0x07;
            str[i++] = d + '0';
        } while (uv != 0 && i < (unsigned int)sizeof(str));

        /* 前缀 (指针或符号) */
        if (f & 1)
        {
            /* 指针: 输出 0x 前缀 */
            str[i++] = 'x';
            str[i++] = '0';
        }
        else if (f & 8)
        {
            /* 负数 */
            str[i++] = '-';
        }

        /* 左填充 */
        for (j = (unsigned int)i; !(f & 2) && j < w; j++)
            __putc(pad);

        /* 数字值 (反转输出) */
        do
        {
            __putc(str[--i]);
        } while (i != 0);

        /* 右填充 */
        while (j++ < w)
            __putc(' ');
    }
}

/* ================================================================
 * 对外 API
 * ================================================================ */

/**
 * @brief 格式化输出到 stdout (fd 1)
 */
int printf(const char *fmt, ...)
{
    char buf[PRINTF_BUF_SIZE];
    char *p = buf;
    size_t remaining = sizeof(buf);
    va_list arp;
    int total = 0;

    __printf_lock();

    va_start(arp, fmt);

    /* 使用内存模式格式化到栈缓冲区 */
    strptr = buf;
    strptr_left = sizeof(buf);
    strptr_limited = 1;

    xvfprintf(fmt, arp);

    va_end(arp);

    /* 计算已写入的字符数 (不包含终止符) */
    total = (int)(strptr - buf);

    /* 写入 stdout，结束时 null 终止符不写入 */
    if (total > 0)
    {
        write(1, buf, (size_t)total);
    }

    /* 重置状态 */
    strptr = NULL;
    strptr_left = 0;
    strptr_limited = 0;

    __printf_unlock();

    return total;
}

/**
 * @brief 格式化输出到字符串 (无长度限制)
 */
int sprintf(char *buf, const char *fmt, ...)
{
    va_list arp;
    int total;

    __printf_lock();

    strptr = buf;
    strptr_left = (size_t)-1;
    strptr_limited = 0;

    va_start(arp, fmt);
    xvfprintf(fmt, arp);
    va_end(arp);

    total = (int)(strptr - buf);
    *strptr = '\0';

    strptr = NULL;
    strptr_left = 0;

    __printf_unlock();

    return total;
}

/**
 * @brief 格式化输出到字符串 (有长度限制)
 *
 * 最多写入 size-1 个字符，末尾始终添加 '\0'。
 */
int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    va_list arp;
    int total;

    if (!buf || size == 0)
        return 0;

    __printf_lock();

    strptr = buf;
    strptr_left = size > 0 ? size - 1 : 0;
    strptr_limited = 1;

    va_start(arp, fmt);
    xvfprintf(fmt, arp);
    va_end(arp);

    total = (int)(strptr - buf);
    *strptr = '\0';

    strptr = NULL;
    strptr_left = 0;
    strptr_limited = 0;

    __printf_unlock();

    return total;
}

/**
 * @brief 输出字符串 + 换行到 stdout
 */
int puts(const char *s)
{
    if (!s)
        return 0;

    __printf_lock();

    size_t len = strlen(s);
    if (len > 0)
        write(1, s, len);
    /* 输出 \r\n (串口终端需要 CRLF) */
    write(1, "\r\n", 2);

    __printf_unlock();

    return (int)len + 1;
}
