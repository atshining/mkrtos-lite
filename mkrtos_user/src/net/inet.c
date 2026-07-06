/**
 * @file inet.c
 * @brief inet_pton / inet_ntop 实现
 */

#include <arpa/inet.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>

/**
 * @brief 将点分十进制 IPv4 字符串转换为网络字节序 32-bit 地址
 *
 * @return 1 成功, 0 非法格式, -1 不支持的地址族
 */
int inet_pton(int af, const char *src, void *dst)
{
    if (src == NULL || dst == NULL) {
        return 0;
    }

    if (af == AF_INET) {
        unsigned int parts[4] = {0, 0, 0, 0};
        int part = 0;
        const char *p = src;

        while (*p) {
            if (*p == '.') {
                part++;
                if (part > 3) return 0;
                p++;
                continue;
            }
            if (*p >= '0' && *p <= '9') {
                parts[part] = parts[part] * 10 + (unsigned int)(*p - '0');
                if (parts[part] > 255) return 0;
            } else {
                return 0; /* invalid char */
            }
            p++;
        }

        if (part != 3) return 0; /* need exactly 4 octets */

        /* 网络字节序 = big-endian: a.b.c.d → (a<<24)|(b<<16)|(c<<8)|d */
        uint32_t addr = ((uint32_t)parts[0] << 24) | ((uint32_t)parts[1] << 16) |
                        ((uint32_t)parts[2] << 8)  | parts[3];
        *(uint32_t *)dst = addr;
        return 1;
    }

    /* IPv6: 处理常见格式 (::1, ::, xxxx::xxxx) */
    if (af == AF_INET6) {
        /* 特例: "::1" (loopback) */
        if (src[0] == ':' && src[1] == ':' && src[2] == '1' && src[3] == '\0') {
            unsigned char *d = (unsigned char *)dst;
            memset(d, 0, 16);
            d[15] = 1;
            return 1;
        }
        /* 特例: "::" (any) */
        if (src[0] == ':' && src[1] == ':' && src[2] == '\0') {
            memset(dst, 0, 16);
            return 1;
        }
        /* 通用 IPv6 格式暂不支持，返回失败 */
        return 0;
    }

    return -1;
}

/**
 * @brief 将网络字节序地址转换为字符串
 */
const char *inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
    if (src == NULL || dst == NULL) {
        return NULL;
    }

    if (af == AF_INET) {
        if (size < 16) {
            return NULL; /* 太短 */
        }

        /* 网络字节序 → a.b.c.d: 最高字节是 a */
        uint32_t addr = *(const uint32_t *)src;
        snprintf(dst, size, "%u.%u.%u.%u",
                 (unsigned int)((addr >> 24) & 0xFF),
                 (unsigned int)((addr >> 16) & 0xFF),
                 (unsigned int)((addr >> 8) & 0xFF),
                 (unsigned int)(addr & 0xFF));
        return dst;
    }

    if (af == AF_INET6) {
        if (size < 40) return NULL; /* INET6_ADDRSTRLEN=46, 至少 40 */

        const unsigned short *w = (const unsigned short *)src;
        /* 简化: 输出完整 8 段十六进制 */
        snprintf(dst, size, "%x:%x:%x:%x:%x:%x:%x:%x",
                 (unsigned int)ntohs(w[0]), (unsigned int)ntohs(w[1]),
                 (unsigned int)ntohs(w[2]), (unsigned int)ntohs(w[3]),
                 (unsigned int)ntohs(w[4]), (unsigned int)ntohs(w[5]),
                 (unsigned int)ntohs(w[6]), (unsigned int)ntohs(w[7]));
        return dst;
    }

    return NULL;
}
