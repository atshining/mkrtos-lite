/**
 * @file printf.c
 * @brief 用户态 printf/sprintf/snprintf/puts 实现
 *
 * 格式化引擎移植自 ChaN xprintf (BSD-like license)，适配为用户态：
 *  - 支持 %f/%e/%E 浮点格式化（已启用），不支持 long long、输入、dump
 *  - 输出通过 write(1, ...) 写入 stdout (内核预打开的 /dev/uart0)
 *  - \n 自动转换为 \r\n
 *  - 预留 __printf_lock/__printf_unlock 接口供未来多线程扩展
 */

#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <stddef.h>
#include <math.h>

/* ================================================================
 * 配置
 * ================================================================ */

#define XF_CRLF       1   /* \n -> \r\n */
#define XF_DPC        '.'  /* 浮点数小数点字符 */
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

/*
 * PIC ABI 下 variadic 参数在栈/寄存器间的分配偏移数。
 *
 * 在 -fpic -fpie 模式下，当函数命名参数占据部分寄存器后，剩余空间不足以
 * 容纳一个 double（2 字），编译器会将所有 variadic 参数放在栈上而非寄存器。
 * 但 callee 的 va_arg 仍从寄存器保存区开始读取，导致前 N 个字读到垃圾。
 *
 * 各函数在调用 xvfprintf 前设置此值，xvfprintf 在读取 float 参数前
 * 跳过对应数量的垃圾字，从栈溢出区读取真正的参数。
 *
 *   printf:  1 命名参数(r0)      → r1/r2/r3 空闲但未使用 → 跳过 3 字
 *   sprintf: 2 命名参数(r0,r1)     → r2/r3 被 caller 使用  → 跳过 0 字
 *   snprintf:3 命名参数(r0,r1,r2)  → r3 空闲但未使用      → 跳过 1 字
 */
static int g_float_va_skip = 0;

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
 * 浮点辅助函数 (ilog10 / i10x / ftoa)
 *
 * 移植自内核 xprintf (ChaN)，用于支持 %f / %e / %E 格式化。
 * 使用整数迭代代替 log10/pow，避免 libm 依赖。
 * ================================================================ */

/**
 * @brief 计算 floor(log10(n))
 *
 * 防御性编程：n <= 0 时直接返回 0（安全默认值），避免死循环和未定义行为。
 * 调用者 ftoa 已保证传入 n > 0，此检查仅作为纵深防御。
 */
__attribute__((noinline))
static int ilog10(double n)
{
    int rv = 0;

    if (n <= 0)
        return 0;

    while (n >= 10)
    {
        if (n >= 100000)
        {
            n /= 100000;
            rv += 5;
        }
        else
        {
            n /= 10;
            rv++;
        }
    }
    while (n < 1)
    {
        if (n < 0.00001)
        {
            n *= 100000;
            rv -= 5;
        }
        else
        {
            n *= 10;
            rv--;
        }
    }
    return rv;
}

/**
 * @brief 计算 10^n (n 可为负数)
 */
__attribute__((noinline))
static double i10x(int n)
{
    double rv = 1;

    while (n > 0)
    {
        if (n >= 5)
        {
            rv *= 100000;
            n -= 5;
        }
        else
        {
            rv *= 10;
            n--;
        }
    }
    while (n < 0)
    {
        if (n <= -5)
        {
            rv /= 100000;
            n += 5;
        }
        else
        {
            rv /= 10;
            n++;
        }
    }
    return rv;
}

/**
 * @brief 浮点数转字符串
 *
 * 使用 union 做 IEEE 754 位检测，避免依赖 math.h 宏或算术运算
 * （val != val / val - val != 0 在 softfp 平台上可能不可靠）。
 *
 * @param buf  输出缓冲区 (至少 SZB_OUTPUT 字节)
 * @param val  待转换的浮点数
 * @param prec 小数位数 (默认 6)
 * @param fmt  'f'=定点, 'e'/'E'=科学计数法
 */
__attribute__((noinline))
static void ftoa(char *buf, double val, int prec, char fmt)
{
    int d;
    int e = 0, m = 0;
    char sign = 0;
    double w;
    const char *er = 0;

    /* ================================================================
     * NaN / INF 检测 — 用 union 访问 IEEE 754 位表示，不依赖算术
     * ================================================================ */
    union {
        double   f;
        struct {
            unsigned int lo;
            unsigned int hi;
        } w;
    } u;
    u.f = val;
    /* IEEE 754 double: exp=0x7FF 为 NaN 或 INF */
    unsigned int exp = (u.w.hi >> 20) & 0x7FF;
    /* 非零尾数 → NaN；零尾数 → INF */
    int is_nan = (exp == 0x7FF) && (u.w.lo != 0 || (u.w.hi & 0xFFFFF) != 0);
    int is_inf = (exp == 0x7FF) && (u.w.lo == 0 && (u.w.hi & 0xFFFFF) == 0);

    if (is_nan)
    {
        er = "NaN";
    }
    else
    {
        if (prec < 0)
            prec = 6;
        if (val < 0)
        {
            val = -val;
            sign = '-';
        }
        /* 正数/零不设 sign，避免错误路径输出多余的 '+' */
        if (is_inf)
        {
            er = "INF";
        }
        else
        {
            if (fmt == 'f')
            {
                /* ====================================================
                 * 定点格式: 四舍五入后逐位输出
                 * ==================================================== */
                if (val > 0)
                {
                    val += i10x(-prec) / 2;
                    m = ilog10(val);
                }
                else
                {
                    /* val == 0: 避免 ilog10(0) 死循环 */
                    val = i10x(-prec) / 2; /* 仅保留舍入增量 */
                    m = ilog10(val);       /* val > 0，安全 */
                }
                if (m < 0)
                    m = 0;
                if (m + prec + 3 >= SZB_OUTPUT)
                    er = "OV";
            }
            else
            {
                /* ====================================================
                 * 科学计数法: 归一化到 [1, 10)
                 * ==================================================== */
                if (val > 0)
                {
                    val += i10x(ilog10(val) - prec) / 2;
                    e = ilog10(val);
                    if (e > 99 || prec + 6 >= SZB_OUTPUT)
                    {
                        er = "OV";
                    }
                    else
                    {
                        if (e < -99)
                            e = -99;
                        val /= i10x(e);
                    }
                }
                /* val == 0 时保持 val=0, e=0, m=0，输出 "0.0...0e+00" */
            }
        }
        if (!er)
        {
            if (sign == '-')
                *buf++ = sign;
            do
            {
                w = i10x(m);
                d = (int)(val / w + 1e-12); /* 加微小数防止 softfp 精度误差导致截断 */
                val -= d * w;
                if (m == -1)
                    *buf++ = XF_DPC;
                *buf++ = (char)('0' + d);
            } while (--m >= -prec);

            if (fmt != 'f')
            {
                *buf++ = fmt;
                if (e < 0)
                {
                    e = -e;
                    *buf++ = '-';
                }
                else
                {
                    *buf++ = '+';
                }
                *buf++ = (char)('0' + e / 10);
                *buf++ = (char)('0' + e % 10);
            }
        }
    }
    if (er)
    {
        if (sign == '-')
            *buf++ = sign;
        do
            *buf++ = *er++;
        while (*er);
    }
    *buf = '\0';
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
        case 'f': /* 浮点数 (定点) */
        case 'e': /* 浮点数 (科学计数法，e 小写) */
        case 'E': /* 浮点数 (科学计数法，E 大写) */
        {
            /*
             * 分两次 va_arg(unsigned int) 读取 double，解决两个 AAPCS 问题：
             *
             * 1) va_arg(double) 的 8 字节对齐会跳过 4 字节（若 va_list 偏移
             *    非对齐），导致 double 高低字错位。
             * 2) PIC (-fpic) 模式下，当命名参数占用多数寄存器以致剩余空间
             *    不足放下 double 时，caller 将所有 variadic 参数放栈上而非
             *    寄存器。但 callee 的 va_arg 仍从寄存器保存区开始读取，前
             *    N 个字为垃圾。外围函数（printf/sprintf/snprintf）在调用
             *    xvfprintf 前设置了 g_float_va_skip，此处跳过垃圾字后从栈
             *    溢出区读取真正的参数。
             */
            union { double d; unsigned int w[2]; } fp_u;
            while (g_float_va_skip > 0) {
                va_arg(arp, unsigned int);
                g_float_va_skip--;
            }
            fp_u.w[0] = va_arg(arp, unsigned int);
            fp_u.w[1] = va_arg(arp, unsigned int);
            ftoa(str, fp_u.d, prec, c);
        }
            for (j = strlen(str); !(f & 2) && j < w; j++)
                __putc(pad);
            for (i = 0; str[i]; i++)
                __putc(str[i]);
            while (j++ < w)
                __putc(' ');
            continue;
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
int printf(const char *restrict fmt, ...)
{
    va_list arp;
    char buf[PRINTF_BUF_SIZE];
    int total = 0;

    __printf_lock();

    va_start(arp, fmt);
    /* 使用内存模式格式化到栈缓冲区 */
    strptr = buf;
    strptr_left = sizeof(buf);
    strptr_limited = 1;

    /* printf 仅有 1 个命名参数(r0)，r1/r2/r3 空闲但 caller 在 PIC 下
     * 将 double 放栈上，va_arg 需跳过 3 个寄存器字才能读到栈上的值 */
    g_float_va_skip = 3;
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
int sprintf(char *restrict buf, const char *restrict fmt, ...)
{
    va_list arp;
    int total;

    __printf_lock();

    strptr = buf;
    strptr_left = (size_t)-1;
    strptr_limited = 0;

    va_start(arp, fmt);
    /* sprintf 有 2 个命名参数(r0,r1)，caller 将 double 放在 r2:r3，
     * va_arg 直接从寄存器保存区读取即可，无需跳过 */
    g_float_va_skip = 0;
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
int snprintf(char *restrict buf, size_t size, const char *restrict fmt, ...)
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
    /* snprintf 有 3 个命名参数(r0,r1,r2)，仅 r3 空闲不足以放 double，
     * PIC 下 caller 将 double 放栈上，va_arg 需跳过 1 个寄存器字 */
    g_float_va_skip = 1;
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
