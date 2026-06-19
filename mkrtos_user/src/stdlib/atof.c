/**
 * @file atof.c
 * @brief atof — 将字符串转换为 double
 *
 * 简化实现：解析可选符号、整数部分、可选小数点和小数部分.
 * 不处理科学计数法 (e/E) — 嵌入式环境通常不需要.
 * 如需科学计数法，请后续移植 strtod.
 */

#include <stdlib.h>
#include <ctype.h>

double atof(const char *s)
{
    double result = 0.0;
    double frac = 0.0;
    double divisor = 1.0;
    int neg = 0;

    /* skip leading whitespace */
    while (isspace((unsigned char)*s)) s++;

    /* optional sign */
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') { s++; }

    /* integer part */
    while (isdigit((unsigned char)*s)) {
        result = result * 10.0 + (*s - '0');
        s++;
    }

    /* fractional part */
    if (*s == '.') {
        s++;
        while (isdigit((unsigned char)*s)) {
            frac = frac * 10.0 + (*s - '0');
            divisor *= 10.0;
            s++;
        }
        result += frac / divisor;
    }

    return neg ? -result : result;
}
