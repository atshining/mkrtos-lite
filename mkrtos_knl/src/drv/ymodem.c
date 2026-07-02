/**
 * @file ymodem.c
 * @brief Ymodem 文件传输协议 — 状态机轮转式实现
 *
 * 基于 chxaitz/Ymodem-rotate-state-machine (MIT License) 移植。
 * 采用非死循环的状态机轮转设计。
 *
 * 适配修改:
 *   - 底层 I/O: mk_console_putc_raw / mk_console_write_raw
 *   - 文件操作: VFS (mk_vfs_open / mk_vfs_read / mk_vfs_write / mk_vfs_close)
 *   - 内存分配: mk_kmem_alloc / mk_kmem_free
 *   - 类型: MKRTOS 标准类型
 *
 * @copyright Copyright (c) 2024
 * Original work Copyright (c) 2015 chxaitz (MIT License)
 */
#include <ymodem.h>
#include <console.h>
#include <vfs.h>
#include <fcntl.h>
#include <kmem.h>
#include <string.h>
#include <xprintf.h>
#include <wait.h>
#include <err.h>

/* ================================================================
 * 内部常量
 * ================================================================ */

#define YMODEM_DATA_SIZE_128  128
#define YMODEM_DATA_SIZE_1024 1024

/* ================================================================
 * 全局状态变量
 * ================================================================ */

static mk_ymodem_rx_state_t ym_rx_status = YMODEM_RX_IDLE;
static mk_ymodem_tx_state_t ym_tx_status = YMODEM_TX_IDLE;
static size_t ym_pac_size;
static size_t ym_seek;
static size_t ym_tx_fil_sz;
static char  *ym_tx_pbuf;
static uint8_t ym_cyc; /**< 发送时的轮转序号 */

/** @brief 协议包接收缓冲区（全局，避免栈上大数组） */
static char ym_packet_buf[YMODEM_MAX_PACKET];

/* ================================================================
 * 用户回调指针
 * ================================================================ */

static ymodem_rx_header_fn  rx_header_cb;
static ymodem_rx_pac_get_fn rx_pac_cb;
static ymodem_rx_finish_fn  rx_finish_cb;

static ymodem_tx_header_fn  tx_header_cb;
static ymodem_tx_pac_get_fn tx_pac_cb;
static ymodem_tx_finish_fn  tx_finish_cb;

/* ================================================================
 * 文件操作上下文
 * ================================================================ */

static int    ym_rx_fd = -1;       /**< 接收文件描述符 */
static size_t ym_rx_fil_sz;        /**< 接收文件大小 */
static int    ym_tx_fd = -1;       /**< 发送文件描述符 */
static char   *ym_tx_fil_nm;       /**< 发送文件名 */
static char   ym_rx_path[64] = "/"; /**< 接收文件存放目录 */

/* ================================================================
 * CRC16 计算
 * ================================================================ */

/**
 * @brief CRC16/XMODEM 校验
 *
 * 多项式: x^16 + x^12 + x^5 + 1 (0x1021)
 * 初始值: 0x0000
 *
 * @param buf   数据缓冲区
 * @param count 字节数
 * @return uint16_t CRC16 校验值
 */
static uint16_t crc16(const uint8_t *buf, size_t count)
{
    uint16_t crc = 0;
    int i;

    while (count--)
    {
        crc = crc ^ ((uint16_t)(*buf++) << 8);

        for (i = 0; i < 8; i++)
        {
            if (crc & 0x8000)
            {
                crc = (uint16_t)(crc << 1) ^ 0x1021;
            }
            else
            {
                crc = (uint16_t)(crc << 1);
            }
        }
    }

    return crc;
}

/* ================================================================
 * 数字/字符串互转
 * ================================================================ */

/**
 * @brief uint32_t 转字符串（外部提供缓冲区）
 *
 * @param val      数值
 * @param buf      输出缓冲区
 * @param buf_size 缓冲区大小（至少 11 字节）
 * @return char* buf
 */
static char *u32_to_str(uint32_t val, char *buf, size_t buf_size)
{
    int pos = (int)buf_size - 1;

    if (buf_size == 0)
    {
        return buf;
    }

    buf[buf_size - 1] = '\0';

    if (val == 0)
    {
        buf[0] = '0';
        return buf;
    }

    while ((val != 0) && (pos > 0))
    {
        buf[--pos] = (char)((val % 10) + '0');
        val /= 10;
    }

    /* 如果所有位数都用满了，从 pos 开始 */
    if (pos > 0)
    {
        return buf + pos;
    }

    return buf;
}

/**
 * @brief 字符串转 uint32_t
 */
static uint32_t str_to_u32(const char *str)
{
    const char *s = str;
    uint32_t acc = 0;
    int c;

    /* 跳过前导空格 */
    do
    {
        c = *s++;
    } while (c == ' ');

    for (; (c >= '0') && (c <= '9'); c = *s++)
    {
        c -= '0';
        acc *= 10;
        acc += (uint32_t)c;
    }

    return acc;
}

/* ================================================================
 * 底层输出（直接写到串口，无时间戳）
 *
 * 测试模式 (CONFIG_KNL_TEST) 下可通过 ymodem_test_hook_output
 * 注入自定义输出函数，用于捕获和验证协议输出。
 * ================================================================ */

#if IS_ENABLED(CONFIG_KNL_TEST)
static void (*ymodem_test_putc)(char) = NULL;
static void (*ymodem_test_putbuf)(char *, size_t) = NULL;
static char  ymodem_test_cap_buf[2048];
static size_t ymodem_test_cap_len;

static void __putchar(char ch)
{
    if (ymodem_test_putc)
    {
        ymodem_test_putc(ch);
    }
    else
    {
        mk_console_putc_raw((int)(unsigned char)ch);
    }

    /* 同时写入捕获缓冲区 */
    if (ymodem_test_cap_len < sizeof(ymodem_test_cap_buf))
    {
        ymodem_test_cap_buf[ymodem_test_cap_len++] = ch;
    }
}

static void __putbuf(char *buf, size_t len)
{
    size_t i;

    if (ymodem_test_putbuf)
    {
        ymodem_test_putbuf(buf, len);
    }
    else
    {
        mk_console_write_raw((const uint8_t *)buf, len);
    }

    /* 同时写入捕获缓冲区 */
    for (i = 0; i < len && ymodem_test_cap_len < sizeof(ymodem_test_cap_buf); i++)
    {
        ymodem_test_cap_buf[ymodem_test_cap_len++] = buf[i];
    }
}
#else
static void __putchar(char ch)
{
    mk_console_putc_raw((int)(unsigned char)ch);
}

static void __putbuf(char *buf, size_t len)
{
    mk_console_write_raw((const uint8_t *)buf, len);
}
#endif /* CONFIG_KNL_TEST */

/* ================================================================
 * 包类型检查
 * ================================================================ */

/**
 * @brief 检查接收到的包是否合法，返回包类型
 *
 * 指令包 (< 128 字节): 所有字节必须相同
 * 数据包 (>= 128 字节): 首字节为 SOH/STX，序号+补码=0xFF，CRC 正确
 *
 * @param buf 包数据
 * @param sz  包大小
 * @return char 包类型字符 (SOH/STX/EOT/ACK/NAK/CAN/CNC)，0xFF 表示无效
 */
static uint8_t ymodem_pac_check(char *buf, size_t sz)
{
    char ch = buf[0];

    if (sz < 128)
    {
        /* 指令包：检查所有字节是否相同 */
        if (ch == EOT || ch == ACK || ch == NAK || ch == CAN || ch == CNC)
        {
            size_t i = 1;
            while (i < sz && buf[i++] == ch)
            {
            }

            if (sz == i)
            {
                return (uint8_t)ch;
            }

            return 0xff;
        }

        return 0xff; /* 错误的指令码 */
    }

    /* 数据包：验证 SOH/STX + 序号 + CRC */
    if (ch == SOH || ch == STX)
    {
        uint16_t crc1 = crc16((uint8_t *)(buf + PACKET_HEADER),
                              sz - PACKET_OVERHEAD);
        uint16_t crc2 = (uint16_t)(((uint16_t)(uint8_t)buf[sz - 2]) * 256
                                   + (uint8_t)buf[sz - 1]);

        if (crc1 == crc2 && 0xff == ((uint8_t)buf[1] + (uint8_t)buf[2]))
        {
            return (uint8_t)ch;
        }

        return 0xff; /* CRC 或序号校验失败 */
    }

    return 0xff; /* 错误的指令码 */
}

/* ================================================================
 * 接收状态机辅助
 * ================================================================ */

/**
 * @brief 检查数据是否全为 0x00（空包）
 */
static int ymodem_pac_is_empty(char *buf, size_t sz)
{
    size_t offset = 0;
    while (buf[offset] == 0x00 && ++offset < sz)
    {
    }

    return (offset == sz);
}

/**
 * @brief 解析头包中的文件名和大小，调用 rx_header 回调
 */
static int ymodem_rx_prepare(char *buf, size_t sz)
{
    char *fil_nm = buf;
    size_t fil_nm_len = strlen(fil_nm);
    size_t fil_sz = (size_t)str_to_u32(buf + fil_nm_len + 1);

    (void)sz;
    return rx_header_cb ? rx_header_cb(fil_nm, fil_sz) : YMODEM_ERR;
}

/* ================================================================
 * 接收状态机
 * ================================================================ */

/**
 * @brief Ymodem 接收状态机入口
 *
 * 每收到一个完整协议包时调用一次。
 * rx_sz == 0 表示超时，发送 'C' 重试。
 */
void mk_ymodem_rx_put(char *buf, size_t rx_sz)
{
    if (0 == rx_sz)
    {
        /* 超时：发送 'C' 尝试建立连接 */
        __putchar('C');
        return;
    }

    switch (ym_rx_status)
    {
    case YMODEM_RX_IDLE:
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case SOH:
        case STX:
            ym_pac_size = ((uint8_t)buf[0] == SOH) ?
                          YMODEM_DATA_SIZE_128 : YMODEM_DATA_SIZE_1024;

            if (ymodem_pac_is_empty(buf + PACKET_HEADER, ym_pac_size))
            {
                /* 空包：传输结束 */
                __putchar(ACK);
                ym_rx_status = YMODEM_RX_EXIT;
                goto rx_exit;
            }
            else
            {
                /* 第一个包：包含文件名和大小 */
                if (ym_pac_size == 128 &&
                    YMODEM_OK == ymodem_rx_prepare(buf + PACKET_HEADER, ym_pac_size))
                {
                    __putchar(ACK);
                    ym_seek = 0;
                    __putchar('C');
                    ym_rx_status = YMODEM_RX_ACK;
                }
                else
                {
                    goto rx_err;
                }
            }
            break;

        case EOT:
            ym_rx_status = YMODEM_RX_EXIT;
            goto rx_exit;

        default:
            goto rx_err;
        }
        break;

    case YMODEM_RX_ACK:
        /* 文件接收状态中 */
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case SOH:
        case STX:
            __putchar(ACK);
            ym_pac_size = ((uint8_t)buf[0] == SOH) ?
                          YMODEM_DATA_SIZE_128 : YMODEM_DATA_SIZE_1024;

            if (rx_pac_cb)
            {
                rx_pac_cb(buf + PACKET_HEADER, ym_seek, ym_pac_size);
            }
            ym_seek += ym_pac_size;
            __putchar('C');
            break;

        case EOT:
            __putchar(NAK);
            ym_rx_status = YMODEM_RX_EOT;
            break;

        case CAN:
            ym_rx_status = YMODEM_RX_ERR;
            goto rx_err;

        default:
            __putchar(NAK);
            break;
        }
        break;

    case YMODEM_RX_EOT:
        /* 等待 EOT 再次确认 */
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case EOT:
            __putchar(ACK);

            if (rx_finish_cb)
            {
                rx_finish_cb(YMODEM_OK);
            }
            ym_rx_status = YMODEM_RX_IDLE;
            break;

        default:
            goto rx_err;
        }
        break;

rx_err:
    case YMODEM_RX_ERR:
        __putchar(CAN);

        if (rx_finish_cb)
        {
            rx_finish_cb(YMODEM_ERR);
        }
        /* fall through */

rx_exit:
    case YMODEM_RX_EXIT:
        ym_rx_status = YMODEM_RX_IDLE;
        return;

    default:
        break;
    }
}

/* ================================================================
 * 发送包构造
 * ================================================================ */

/**
 * @brief 构造数据包（不含数据内容）
 *
 * @param pbuf   包缓冲区起始地址
 * @param pac_sz 数据区大小 (128 或 1024)
 * @return uint8_t YMODEM_ERR(1) — 实际无错误路径
 */
static uint8_t ymodem_tx_make_pac_data(char *pbuf, size_t pac_sz)
{
    uint16_t crc;

    pbuf[0] = (pac_sz == 128) ? (char)SOH : (char)STX;
    pbuf[1] = (char)ym_cyc;
    pbuf[2] = (char)(~ym_cyc);

    /*
     * CRC16 仅覆盖数据区 (pbuf+PACKET_HEADER, pac_sz 字节)，
     * 符合标准 Ymodem 规范。原参考实现覆盖了包头 + 数据，
     * 与接收方的 pac_check 校验范围不一致。
     */
    crc = crc16((const uint8_t *)(pbuf + PACKET_HEADER), pac_sz);
    pbuf[PACKET_HEADER + pac_sz]     = (char)(crc / 256);
    pbuf[PACKET_HEADER + pac_sz + 1] = (char)(crc & 0x00ff);
    ym_cyc++;

    return YMODEM_ERR; /* 原接口设计如此，表示"无信息" */
}

/**
 * @brief 构造包头包（包含文件名和大小信息）
 */
static uint8_t ymodem_tx_make_pac_header(char *pbuf, char *fil_nm, size_t fil_sz)
{
    memset(pbuf + PACKET_HEADER, 0, 128);

    if (fil_nm)
    {
        size_t nm_len = strlen(fil_nm);

        strcpy(pbuf + PACKET_HEADER, fil_nm);
        /* 直接将文件大小字符串写入包头数据区的对应位置 */
        u32_to_str((uint32_t)fil_sz,
                   pbuf + PACKET_HEADER + nm_len + 1,
                   128 - nm_len - 1);
    }

    ym_cyc = 0x00;
    ymodem_tx_make_pac_data(pbuf, 128);

    return YMODEM_ERR;
}

/* ================================================================
 * 发送状态机
 * ================================================================ */

/**
 * @brief Ymodem 发送状态机入口
 *
 * 每收到一个完整协议包时调用一次。
 * rx_sz == 0 表示超时，发送 'C' 重试。
 */
void mk_ymodem_tx_put(char *buf, size_t rx_sz)
{
    if (0 == rx_sz)
    {
        /* 超时：发送 'C' 尝试建立连接 */
        __putchar('C');
        return;
    }

    char *fil_nm = NULL;
    size_t fil_sz = 0;

    switch (ym_tx_status)
    {
    case YMODEM_TX_IDLE:
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case CNC:
        {
            if (NULL == ym_tx_pbuf)
            {
                ym_tx_pbuf = (char *)mk_kmem_alloc(PACKET_OVERHEAD + YMODEM_DATA_MAX_SIZE);
                if (NULL == ym_tx_pbuf)
                {
                    break; /* 内存不足 */
                }
            }

            if (tx_header_cb && YMODEM_OK == tx_header_cb(&fil_nm, &fil_sz))
            {
                /* 封装包头包并发送 */
                ym_tx_fil_sz = fil_sz;
                ymodem_tx_make_pac_header(ym_tx_pbuf, fil_nm, fil_sz);
                __putbuf(ym_tx_pbuf, PACKET_OVERHEAD + PACKET_SIZE);
                ym_tx_status = YMODEM_TX_IDLE_ACK;
            }
            else
            {
                /* 无文件或错误：发送空包 */
                ymodem_tx_make_pac_header(ym_tx_pbuf, NULL, 0);
                __putbuf(ym_tx_pbuf, PACKET_OVERHEAD + PACKET_SIZE);
            }
        }
        break;

        case CAN:
            ym_tx_status = YMODEM_TX_ERR;
            goto tx_err;

        default:
            goto tx_err;
        }
        break;

    case YMODEM_TX_IDLE_ACK:
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case ACK:
            /* 接收方确认包头，准备发送数据 */
            ym_tx_status = YMODEM_TX_DATA;
            break;

        case NAK:
            /* 接收方要求重发包头 */
            ym_tx_status = YMODEM_TX_IDLE;
            break;

        default:
            break;
        }
        break;

tx_data:
    case YMODEM_TX_DATA:
        /* 文件发送状态中 */
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case CNC:
            if (tx_pac_cb && YMODEM_OK == tx_pac_cb(
                    ym_tx_pbuf + PACKET_HEADER, ym_seek, YMODEM_DATA_MAX_SIZE))
            {
                if (YMODEM_ERR /* always */ == ymodem_tx_make_pac_data(
                        ym_tx_pbuf, YMODEM_DATA_MAX_SIZE))
                {
                    __putbuf(ym_tx_pbuf, PACKET_OVERHEAD + YMODEM_DATA_MAX_SIZE);
                    ym_tx_status = YMODEM_TX_DATA_ACK;
                }
                else
                {
                    ym_tx_status = YMODEM_TX_ERR;
                    goto tx_err;
                }
            }
            break;

        case CAN:
            ym_tx_status = YMODEM_TX_ERR;
            goto tx_err;

        default:
            break;
        }
        break;

    case YMODEM_TX_DATA_ACK:
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case ACK:
            ym_seek += YMODEM_DATA_MAX_SIZE;

            if (ym_seek < ym_tx_fil_sz)
            {
                ym_tx_status = YMODEM_TX_DATA_ACK;
            }
            else
            {
                /* 数据发送完毕 */
                ym_tx_status = YMODEM_TX_EOT;
                __putchar(EOT);
            }
            break;

        case CNC:
            /* 接收方不先应答 ACK 而是直接发 'C' */
            ym_seek += YMODEM_DATA_MAX_SIZE;

            if (ym_seek < ym_tx_fil_sz)
            {
                ym_tx_status = YMODEM_TX_DATA_ACK;
                goto tx_data; /* 立即发送下一包 */
            }
            else
            {
                ym_tx_status = YMODEM_TX_EOT;
                __putchar(EOT);
            }
            break;

        default:
            break;
        }
        break;

    case YMODEM_TX_EOT:
        switch (ymodem_pac_check(buf, rx_sz))
        {
        case NAK:
            __putchar(EOT);
            break;

        case ACK:
            __putchar(ACK);

            if (tx_finish_cb)
            {
                tx_finish_cb(YMODEM_OK);
            }
            ym_tx_status = YMODEM_TX_IDLE;
            break;

        default:
            break;
        }
        break;

tx_err:
    case YMODEM_TX_ERR:
        __putchar(CAN);

        if (tx_finish_cb)
        {
            tx_finish_cb(YMODEM_ERR);
        }
        /* fall through */

    case YMODEM_TX_EXIT:
        ym_tx_status = YMODEM_TX_IDLE;

        if (ym_tx_pbuf)
        {
            mk_kmem_free(ym_tx_pbuf);
            ym_tx_pbuf = NULL;
        }
        return;

    default:
        break;
    }
}

/* ================================================================
 * 回调设置
 * ================================================================ */

void mk_ymodem_set_rx_callbacks(ymodem_rx_header_fn header,
                              ymodem_rx_pac_get_fn pac,
                              ymodem_rx_finish_fn finish)
{
    rx_header_cb = header;
    rx_pac_cb    = pac;
    rx_finish_cb = finish;
}

void mk_ymodem_set_tx_callbacks(ymodem_tx_header_fn header,
                              ymodem_tx_pac_get_fn pac,
                              ymodem_tx_finish_fn finish)
{
    tx_header_cb = header;
    tx_pac_cb    = pac;
    tx_finish_cb = finish;
}

int mk_ymodem_tx_set_file(const char *fil_nm)
{
    if (!fil_nm)
    {
        return YMODEM_ERR;
    }

    /* 释放之前的文件名 */
    if (ym_tx_fil_nm)
    {
        mk_kmem_free(ym_tx_fil_nm);
        ym_tx_fil_nm = NULL;
    }

    size_t len = strlen(fil_nm);
    ym_tx_fil_nm = (char *)mk_kmem_alloc(len + 1);
    if (!ym_tx_fil_nm)
    {
        return YMODEM_ERR;
    }

    memcpy(ym_tx_fil_nm, fil_nm, len);
    ym_tx_fil_nm[len] = '\0';

    return YMODEM_OK;
}

void mk_ymodem_set_rx_path(const char *path)
{
    if (path)
    {
        size_t len = strlen(path);
        if (len < sizeof(ym_rx_path))
        {
            strcpy(ym_rx_path, path);
        }
    }
}

/* ================================================================
 * 状态查询
 * ================================================================ */

mk_ymodem_rx_state_t mk_ymodem_rx_get_state(void)
{
    return ym_rx_status;
}

mk_ymodem_tx_state_t mk_ymodem_tx_get_state(void)
{
    return ym_tx_status;
}

void mk_ymodem_reset(void)
{
    ym_rx_status = YMODEM_RX_IDLE;
    ym_tx_status = YMODEM_TX_IDLE;
    ym_seek = 0;
    ym_cyc = 0;

    /* 关闭可能遗留的文件 */
    if (ym_rx_fd >= 0)
    {
        mk_vfs_close(ym_rx_fd);
        ym_rx_fd = -1;
    }

    if (ym_tx_fd >= 0)
    {
        mk_vfs_close(ym_tx_fd);
        ym_tx_fd = -1;
    }

    if (ym_tx_fil_nm)
    {
        mk_kmem_free(ym_tx_fil_nm);
        ym_tx_fil_nm = NULL;
    }
}

/* ================================================================
 * 默认 VFS 回调实现
 * ================================================================ */

/**
 * @brief 接收文件头 — 通过 VFS 创建文件
 */
static int ymodem_vfs_rx_header(const char *fil_nm, size_t fil_sz)
{
    char path[128];

    /* 拼接保存路径 */
    if (ym_rx_path[0] == '/' && ym_rx_path[1] == '\0')
    {
        /* 根目录 */
        xsnprintf(path, sizeof(path), "/%s", fil_nm);
    }
    else
    {
        xsnprintf(path, sizeof(path), "%s/%s", ym_rx_path, fil_nm);
    }

    ym_rx_fd = mk_vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (ym_rx_fd < 0)
    {
        return YMODEM_ERR;
    }

    ym_rx_fil_sz = fil_sz;

    return YMODEM_OK;
}

/**
 * @brief 接收数据块 — 通过 VFS 写入文件
 *
 * 最后一个数据包的填充字节不写入文件，确保存储大小与发送方声明的文件大小一致。
 */
static int ymodem_vfs_rx_pac_get(const char *buf, size_t offset, size_t size)
{
    ssize_t written;
    size_t write_sz = size;

    if (ym_rx_fd < 0)
    {
        return YMODEM_ERR;
    }

    /* 最后一个数据包可能包含填充字节，只写入实际数据 */
    if (offset + size > ym_rx_fil_sz)
    {
        write_sz = ym_rx_fil_sz - offset;
    }

    mk_vfs_lseek(ym_rx_fd, (off_t)offset, 0); /* SEEK_SET */

    written = mk_vfs_write(ym_rx_fd, (const uint8_t *)buf, write_sz);
    if (written < 0 || (size_t)written != (ssize_t)write_sz)
    {
        return YMODEM_ERR;
    }

    return YMODEM_OK;
}

/**
 * @brief 接收完成 — 通过 VFS 关闭文件
 */
static int ymodem_vfs_rx_finish(int status)
{
    (void)status;

    if (ym_rx_fd >= 0)
    {
        mk_vfs_close(ym_rx_fd);
        ym_rx_fd = -1;
    }

    return YMODEM_OK;
}

/**
 * @brief 发送文件头 — 通过 VFS 打开文件
 */
static int ymodem_vfs_tx_header(char **fil_nm, size_t *fil_sz)
{
    if (!ym_tx_fil_nm)
    {
        return YMODEM_ERR;
    }

    ym_tx_fd = mk_vfs_open(ym_tx_fil_nm, O_RDONLY);
    if (ym_tx_fd < 0)
    {
        return YMODEM_ERR;
    }

    /* 获取文件大小 */
    off_t end = mk_vfs_lseek(ym_tx_fd, 0, 2); /* SEEK_END */
    if (end < 0)
    {
        mk_vfs_close(ym_tx_fd);
        ym_tx_fd = -1;
        return YMODEM_ERR;
    }

    mk_vfs_lseek(ym_tx_fd, 0, 0); /* 回到开头 */

    *fil_nm = ym_tx_fil_nm;
    *fil_sz = (size_t)end;

    return YMODEM_OK;
}

/**
 * @brief 发送数据块 — 通过 VFS 读取文件
 */
static int ymodem_vfs_tx_pac_get(char *buf, size_t offset, size_t size)
{
    ssize_t n;

    if (ym_tx_fd < 0)
    {
        return YMODEM_ERR;
    }

    (void)offset;
    /* 使用 VFS 的顺序读，不显式 seek */
    n = mk_vfs_read(ym_tx_fd, (uint8_t *)buf, size);
    if (n < 0)
    {
        return YMODEM_ERR;
    }

    /* 如果读到的数据不足 size，用 0x1A (Ctrl-Z) 填充 */
    if ((size_t)n < size)
    {
        memset(buf + n, 0x1A, size - (size_t)n);
    }

    return YMODEM_OK;
}

/**
 * @brief 发送完成 — 通过 VFS 关闭文件
 */
static int ymodem_vfs_tx_finish(int status)
{
    (void)status;

    if (ym_tx_fd >= 0)
    {
        mk_vfs_close(ym_tx_fd);
        ym_tx_fd = -1;
    }

    return YMODEM_OK;
}

/* ================================================================
 * 包读取器
 * ================================================================ */

/**
 * @brief 从 UART 读取一个完整的 Ymodem 协议包
 *
 * 根据首字节识别包类型并读取完整包：
 *   - SOH: 共 133 字节
 *   - STX: 共 1029 字节
 *   - 控制字符 (EOT/ACK/NAK/CAN/CNC): 单个字节
 *
 * 内部使用非阻塞读取 + mk_schedule_timeout_ns 实现超时轮询。
 *
 * @param uart       字符设备
 * @param buf        输出缓冲区
 * @param size       缓冲区大小 (至少 YMODEM_MAX_PACKET)
 * @param timeout_ms 首字节超时 (ms)，0=永久等待（阻塞）
 * @return int >0: 包大小, 0: 超时, <0: 错误
 */
int mk_ymodem_read_packet(mk_chardev_t *uart, char *buf, size_t size, int timeout_ms)
{
    int ret;
    size_t expected;
    size_t total;
    size_t remain;
    uint64_t elapsed_ns = 0;
    const uint64_t poll_interval_ns = 10000000ULL; /* 10ms */
    uint64_t timeout_ns = (uint64_t)timeout_ms * 1000000ULL;

    if (!uart || !buf || size == 0)
    {
        return -1;
    }

    /* 读取首字节（带超时的轮询） */
    if (timeout_ms > 0)
    {
        while (1)
        {
            ret = mk_chardev_read(uart, (uint8_t *)buf, 1, O_NONBLOCK);
            if (ret > 0)
            {
                break; /* 收到数据 */
            }

            if (elapsed_ns >= timeout_ns)
            {
                return 0; /* 超时 */
            }

            mk_schedule_timeout_ns(poll_interval_ns);
            elapsed_ns += poll_interval_ns;
        }
    }
    else
    {
        /* 永久等待（阻塞模式） */
        ret = mk_chardev_read(uart, (uint8_t *)buf, 1, 0);
        if (ret <= 0)
        {
            return 0;
        }
    }

    /* 根据首字节确定期望包大小 */
    switch ((uint8_t)buf[0])
    {
    case SOH:
        expected = PACKET_HEADER + PACKET_SIZE + PACKET_TRAILER; /* 133 */
        break;

    case STX:
        expected = PACKET_HEADER + YMODEM_DATA_MAX_SIZE + PACKET_TRAILER; /* 1029 */
        break;

    case EOT:
    case ACK:
    case NAK:
    case CAN:
    case CNC:
        /* 控制字符：返回单字节 */
        return 1;

    default:
        /* 未知字节：可能是噪声，返回单字节让状态机处理 */
        return 1;
    }

    if (expected > size)
    {
        return -E2BIG; /* 缓冲区太小 */
    }

    /*
     * 读取剩余字节（带超时）
     *
     * 使用非阻塞读+轮询，避免发送方中断导致永久阻塞。
     * 超时时间与首字节相同（timeout_ms），用剩余时间。
     */
    total = 1;
    remain = expected - 1;

    if (timeout_ms > 0)
    {
        /*
         * 剩余字节与首字节共享总超时 time_ms。
         * elapsed_ns 从首字节开始累积，此处继续累积。
         */
        while (remain > 0)
        {
            ret = mk_chardev_read(uart, (uint8_t *)(buf + total), remain, O_NONBLOCK);
            if (ret > 0)
            {
                total += (size_t)ret;
                remain -= (size_t)ret;
                continue;
            }

            /* 无数据，检查超时 */
            if (elapsed_ns >= timeout_ns)
            {
                /* 总超时：返回已读字节数，让状态机处理不完整包 */
                return (int)total;
            }

            mk_schedule_timeout_ns(poll_interval_ns);
            elapsed_ns += poll_interval_ns;
        }
    }
    else
    {
        /* timeout_ms == 0: 永久等待（阻塞模式） */
        while (remain > 0)
        {
            ret = mk_chardev_read(uart, (uint8_t *)(buf + total), remain, 0);
            if (ret <= 0)
            {
                return (int)total;
            }

            total += (size_t)ret;
            remain -= (size_t)ret;
        }
    }

    return (int)total;
}

/* ================================================================
 * 传输循环（高层封装）
 * ================================================================ */

/**
 * @brief 执行 Ymodem 接收流程
 */
int mk_ymodem_run_rx(mk_chardev_t *uart)
{
    int err_count = 0;
    int len;
    int running = 0;

    /* 注册默认 VFS 回调 */
    mk_ymodem_set_rx_callbacks(ymodem_vfs_rx_header,
                             ymodem_vfs_rx_pac_get,
                             ymodem_vfs_rx_finish);

    /* 重置状态机到 IDLE */
    ym_rx_status = YMODEM_RX_IDLE;
    __putchar('C'); /* 发送初始握手 */

    while (1)
    {
        len = mk_ymodem_read_packet(uart, ym_packet_buf, sizeof(ym_packet_buf), YMODEM_TIMEOUT_MS);

        if (len == 0)
        {
            /* 超时：如果没有进入传输中，则重发 'C' */
            err_count++;

            if (err_count > YMODEM_MAX_ERRORS && running)
            {
                /* 传输中多次超时，取消 */
                mk_ymodem_rx_put((char *)"\x18\x18", 2);
                return YMODEM_ERR;
            }

            if (!running)
            {
                /* 还没开始传输，继续发送 'C' */
                __putchar('C');
            }
            else
            {
                /* 传输中超时，通知状态机 */
                mk_ymodem_rx_put(NULL, 0);
            }
            continue;
        }

        if (len < 0)
        {
            return YMODEM_ERR;
        }

        err_count = 0;
        running = 1;
        mk_ymodem_rx_put(ym_packet_buf, (size_t)len);

        /* 状态机回到 IDLE 表示传输结束 */
        if (ym_rx_status == YMODEM_RX_IDLE)
        {
            break;
        }
    }

    return YMODEM_OK;
}

/**
 * @brief 执行 Ymodem 发送流程
 */
int mk_ymodem_run_tx(mk_chardev_t *uart)
{
    int err_count = 0;
    int len;
    int started = 0;

    /* 注册默认 VFS 回调 */
    mk_ymodem_set_tx_callbacks(ymodem_vfs_tx_header,
                             ymodem_vfs_tx_pac_get,
                             ymodem_vfs_tx_finish);

    /* 重置状态机 */
    ym_tx_status = YMODEM_TX_IDLE;
    ym_seek = 0;

    /* 等待接收方发送 'C' 并完成传输 */
    while (1)
    {
        len = mk_ymodem_read_packet(uart, ym_packet_buf, sizeof(ym_packet_buf), YMODEM_TIMEOUT_MS);

        if (len == 0)
        {
            err_count++;

            if (err_count > YMODEM_MAX_ERRORS && started)
            {
                mk_ymodem_tx_put((char *)"\x18\x18", 2);
                return YMODEM_ERR;
            }
            continue;
        }

        if (len < 0)
        {
            return YMODEM_ERR;
        }

        err_count = 0;

        if (!started && len >= 1 && (uint8_t)ym_packet_buf[0] == CNC)
        {
            started = 1;
        }

        mk_ymodem_tx_put(ym_packet_buf, (size_t)len);

        /* 状态机回到 IDLE 表示传输结束 */
        if (ym_tx_status == YMODEM_TX_IDLE)
        {
            break;
        }
    }

    /* 清理发送缓冲区 */
    if (ym_tx_pbuf)
    {
        mk_kmem_free(ym_tx_pbuf);
        ym_tx_pbuf = NULL;
    }

    return YMODEM_OK;
}

/* ================================================================
 * 测试钩子（仅 CONFIG_KNL_TEST 时编译）
 * ================================================================ */

#if IS_ENABLED(CONFIG_KNL_TEST)

void ymodem_test_hook_output(void (*putc_fn)(char),
                              void (*putbuf_fn)(char *, size_t))
{
    ymodem_test_putc   = putc_fn;
    ymodem_test_putbuf = putbuf_fn;
    ymodem_test_cap_len = 0;
}

void ymodem_test_get_capture(char *buf, size_t *len)
{
    if (buf && len)
    {
        if (*len > ymodem_test_cap_len)
        {
            *len = ymodem_test_cap_len;
        }
        memcpy(buf, ymodem_test_cap_buf, *len);
    }
}

void mk_ymodem_test_clear_capture(void)
{
    ymodem_test_cap_len = 0;
    memset(ymodem_test_cap_buf, 0, sizeof(ymodem_test_cap_buf));
}

uint16_t ymodem_test_crc16(const uint8_t *buf, size_t count)
{
    return crc16(buf, count);
}

uint8_t ymodem_test_pac_check(char *buf, size_t sz)
{
    return ymodem_pac_check(buf, sz);
}

#endif /* CONFIG_KNL_TEST */
