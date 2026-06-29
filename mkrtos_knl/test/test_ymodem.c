/**
 * @file test_ymodem.c
 * @brief Ymodem 协议单元测试
 *
 * 覆盖：
 *   1. CRC16 校验
 *   2. 协议包合法性检查
 *   3. 发包构造
 *   4. RX 状态机流程
 *   5. TX 状态机流程
 *
 * 测试模式通过 ymodem_test_hook_output() 注入捕获回调，
 * 使状态机输出重定向到捕获缓冲区，便于断言验证。
 *
 * @copyright Copyright (c) 2024
 */
#include <test.h>
#include <ymodem.h>
#include <string.h>
#include <printk.h>
#include <kmem.h>

/* ================================================================
 * 测试辅助
 * ================================================================ */

/** @brief 捕获输出断言辅助 */
static char   test_cap[256];
static size_t test_cap_len;

static void test_putc_cb(char ch)
{
    if (test_cap_len < sizeof(test_cap))
    {
        test_cap[test_cap_len++] = ch;
    }
}

static void test_putbuf_cb(char *buf, size_t len)
{
    size_t i;
    for (i = 0; i < len && test_cap_len < sizeof(test_cap); i++)
    {
        test_cap[test_cap_len++] = buf[i];
    }
}

static void test_capture_start(void)
{
    test_cap_len = 0;
    memset(test_cap, 0, sizeof(test_cap));
    ymodem_test_hook_output(test_putc_cb, test_putbuf_cb);
}

static void test_capture_stop(void)
{
    ymodem_test_hook_output(NULL, NULL);
}

static int cap_starts_with(const char *s)
{
    size_t slen = strlen(s);
    if (test_cap_len < slen)
    {
        return 0;
    }
    return (memcmp(test_cap, s, slen) == 0);
}

static int cap_contains(char ch)
{
    size_t i;
    for (i = 0; i < test_cap_len; i++)
    {
        if ((unsigned char)test_cap[i] == (unsigned char)ch)
        {
            return 1;
        }
    }
    return 0;
}

/* ================================================================
 * 回调桩
 * ================================================================ */

static int   stub_rx_fd   = -1;
static char  stub_rx_name[64];
static size_t stub_rx_size;
static int   stub_rx_finish_status;

static int stub_rx_header(const char *fil_nm, size_t fil_sz)
{
    strncpy(stub_rx_name, fil_nm, sizeof(stub_rx_name) - 1);
    stub_rx_size = fil_sz;
    stub_rx_fd   = 100; /* 虚拟 fd */
    return YMODEM_OK;
}

static int stub_rx_pac_get(const char *buf, size_t offset, size_t size)
{
    (void)buf;
    (void)offset;
    (void)size;
    return YMODEM_OK;
}

static int stub_rx_finish(int status)
{
    stub_rx_fd = -1;
    stub_rx_finish_status = status;
    return YMODEM_OK;
}

static int   stub_tx_fd = -1;
static char *stub_tx_name = NULL;
static size_t stub_tx_size;
static int   stub_tx_finish_status;

static int stub_tx_header(char **fil_nm, size_t *fil_sz)
{
    *fil_nm = stub_tx_name;
    *fil_sz = stub_tx_size;
    return YMODEM_OK;
}

static int stub_tx_pac_get(char *buf, size_t offset, size_t size)
{
    (void)offset;
    /* 用 0x1A (Ctrl-Z) 填充模拟文件数据 */
    memset(buf, 0x1A, size);
    return YMODEM_OK;
}

static int stub_tx_finish(int status)
{
    stub_tx_fd = -1;
    stub_tx_finish_status = status;
    return YMODEM_OK;
}

static void test_setup_rx_stubs(void)
{
    stub_rx_fd = -1;
    memset(stub_rx_name, 0, sizeof(stub_rx_name));
    stub_rx_size = 0;
    stub_rx_finish_status = -1;
    mk_ymodem_set_rx_callbacks(stub_rx_header, stub_rx_pac_get, stub_rx_finish);
}

static void test_setup_tx_stubs(const char *name, size_t size)
{
    stub_tx_fd = -1;
    stub_tx_name = (char *)name;
    stub_tx_size = size;
    stub_tx_finish_status = -1;
    mk_ymodem_set_tx_callbacks(stub_tx_header, stub_tx_pac_get, stub_tx_finish);
}

/* ================================================================
 * 辅助：手工构造一个完整数据包
 * ================================================================ */

/**
 * @brief 构造一个 Ymodem 数据包（含 CRC）
 *
 * @param buf   输出缓冲区 (至少 header + data + trailer)
 * @param start SOH 或 STX
 * @param seq   序号
 * @param data  数据
 * @param dlen  数据长度 (128 或 1024)
 * @return size_t 总包大小
 */
static size_t make_data_packet(char *buf, char start, uint8_t seq,
                               const char *data, size_t dlen)
{
    uint16_t crc;
    size_t total = (size_t)PACKET_HEADER + dlen + PACKET_TRAILER;

    buf[0] = start;
    buf[1] = (char)seq;
    buf[2] = (char)(~seq);
    memcpy(buf + PACKET_HEADER, data, dlen);
    /* CRC16 仅覆盖数据区，与 Ymodem 标准规范一致 */
    crc = ymodem_test_crc16((const uint8_t *)(buf + PACKET_HEADER), dlen);
    buf[PACKET_HEADER + dlen]     = (char)(crc / 256);
    buf[PACKET_HEADER + dlen + 1] = (char)(crc & 0x00ff);

    return total;
}

/**
 * @brief 构造一个 Ymodem 头包（文件名+大小）
 */
static size_t make_header_packet(char *buf, const char *name, size_t size)
{
    size_t name_len = strlen(name);
    size_t dlen = (size_t)PACKET_SIZE;

    memset(buf + PACKET_HEADER, 0, dlen);
    strcpy(buf + PACKET_HEADER, name);
    strcpy(buf + PACKET_HEADER + name_len + 1, "1234"); /* 文件大小字符串 */

    return make_data_packet(buf, SOH, 0x00,
                            buf + PACKET_HEADER, dlen);
}

/* ================================================================
 * 测试用例：CRC16
 * ================================================================ */

static int test_crc16_known(void)
{
    /* 已知测试向量: 空数据 */
    uint16_t crc = ymodem_test_crc16((const uint8_t *)"", 0);
    TEST_ASSERT(crc == 0, "CRC16 of empty should be 0");
    return 0;
}

static int test_crc16_123456789(void)
{
    /* 标准 CRC-16/XMODEM 测试向量 */
    const uint8_t data[] = "123456789";
    uint16_t crc = ymodem_test_crc16(data, 9);
    TEST_ASSERT(crc == 0x31C3, "CRC16(123456789) should be 0x31C3");
    return 0;
}

static int test_crc16_single(void)
{
    uint16_t crc = ymodem_test_crc16((const uint8_t *)"A", 1);
    TEST_ASSERT(crc != 0, "CRC16 of single byte should be non-zero");
    return 0;
}

/* ================================================================
 * 测试用例：协议包检查
 * ================================================================ */

static int test_pac_check_command_ack(void)
{
    char buf[4] = { ACK, ACK, ACK, ACK };
    uint8_t t = ymodem_test_pac_check(buf, 4);
    TEST_ASSERT(t == ACK, "All ACK bytes should be detected as ACK");
    return 0;
}

static int test_pac_check_command_nak(void)
{
    char buf[3] = { NAK, NAK, NAK };
    uint8_t t = ymodem_test_pac_check(buf, 3);
    TEST_ASSERT(t == NAK, "All NAK bytes should be detected as NAK");
    return 0;
}

static int test_pac_check_command_can(void)
{
    char buf[2] = { CAN, CAN };
    uint8_t t = ymodem_test_pac_check(buf, 2);
    TEST_ASSERT(t == CAN, "All CAN bytes should be detected as CAN");
    return 0;
}

static int test_pac_check_command_eot(void)
{
    char buf[1] = { EOT };
    uint8_t t = ymodem_test_pac_check(buf, 1);
    TEST_ASSERT(t == EOT, "Single EOT should be detected");
    return 0;
}

static int test_pac_check_command_cnc(void)
{
    char buf[3] = { CNC, CNC, CNC };
    uint8_t t = ymodem_test_pac_check(buf, 3);
    TEST_ASSERT(t == CNC, "All CNC bytes should be detected as CNC");
    return 0;
}

static int test_pac_check_mixed_fails(void)
{
    /* 混合字节 — 不全是相同字符 */
    char buf[4] = { ACK, NAK, ACK, ACK };
    uint8_t t = ymodem_test_pac_check(buf, 4);
    TEST_ASSERT(t == 0xff, "Mixed command bytes should be invalid");
    return 0;
}

static int test_pac_check_data_128_valid(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    char data[128];
    memset(data, 0x55, sizeof(data));
    make_data_packet(buf, SOH, 0x01, data, 128);

    uint8_t t = ymodem_test_pac_check(buf,
                                       PACKET_OVERHEAD + PACKET_SIZE);
    TEST_ASSERT(t == SOH, "Valid 128B data packet should return SOH");
    return 0;
}

#if IS_ENABLED(CONFIG_YMODEM_1K_PACKET)
static int test_pac_check_data_1k_valid(void)
{
    char buf[PACKET_OVERHEAD + PACKET_1K_SIZE];
    char data[1024];
    memset(data, 0xAA, sizeof(data));
    make_data_packet(buf, STX, 0x01, data, 1024);

    uint8_t t = ymodem_test_pac_check(buf,
                                       PACKET_OVERHEAD + PACKET_1K_SIZE);
    TEST_ASSERT(t == STX, "Valid 1KB data packet should return STX");
    return 0;
}
#else
static int test_pac_check_1k_disabled(void)
{
    /* 1K 禁用时，STX 包应在读包阶段因缓冲区太小被拒绝 */
    TEST_ASSERT(YMODEM_MAX_PACKET < PACKET_OVERHEAD + PACKET_1K_SIZE,
                "MAX_PACKET should be smaller than 1K total when disabled");
    return 0;
}
#endif

static int test_pac_check_data_bad_crc(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    char data[128];
    memset(data, 0x55, sizeof(data));
    make_data_packet(buf, SOH, 0x01, data, 128);
    /* 破坏 CRC */
    buf[PACKET_OVERHEAD + PACKET_SIZE - 1] ^= 0xFF;

    uint8_t t = ymodem_test_pac_check(buf,
                                       PACKET_OVERHEAD + PACKET_SIZE);
    TEST_ASSERT(t == 0xff, "Bad CRC data packet should be invalid");
    return 0;
}

static int test_pac_check_data_bad_seq(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    char data[128];
    memset(data, 0x55, sizeof(data));
    make_data_packet(buf, SOH, 0x01, data, 128);
    /* 破坏序号: seq + ~seq != 0xFF */
    buf[1] = 0x00;
    buf[2] = 0x00;

    uint8_t t = ymodem_test_pac_check(buf,
                                       PACKET_OVERHEAD + PACKET_SIZE);
    TEST_ASSERT(t == 0xff, "Bad seq data packet should be invalid");
    return 0;
}

static int test_pac_check_unknown_header(void)
{
    char buf[130];
    memset(buf, 0x00, sizeof(buf));
    buf[0] = 0x99; /* 未知首字节 */

    uint8_t t = ymodem_test_pac_check(buf, 130);
    TEST_ASSERT(t == 0xff, "Unknown header should be invalid");
    return 0;
}

/* ================================================================
 * 测试用例：RX 状态机
 * ================================================================ */

static int test_rx_timeout_sends_c(void)
{
    test_setup_rx_stubs();
    mk_ymodem_reset();
    test_capture_start();

    /* 超时：应发送 'C' */
    mk_ymodem_rx_put(NULL, 0);

    test_capture_stop();
    TEST_ASSERT(cap_contains('C'), "RX timeout should send 'C'");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_IDLE,
                "After timeout, state should still be IDLE");
    return 0;
}

static int test_rx_empty_packet_exits(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    char data[128];
    memset(data, 0x00, sizeof(data)); /* 全零 = 空包 */
    make_data_packet(buf, SOH, 0x00, data, 128);

    test_setup_rx_stubs();
    mk_ymodem_reset();
    test_capture_start();

    mk_ymodem_rx_put(buf, PACKET_OVERHEAD + PACKET_SIZE);

    test_capture_stop();
    /* 空包 → ACK 然后退回到 IDLE */
    TEST_ASSERT(cap_contains(ACK), "Empty packet should trigger ACK");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_IDLE,
                "After empty packet, should return to IDLE");
    return 0;
}

static int test_rx_eot_in_idle_exits(void)
{
    test_setup_rx_stubs();
    mk_ymodem_reset();
    test_capture_start();

    mk_ymodem_rx_put((char *)"\x04", 1); /* EOT */

    test_capture_stop();
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_IDLE,
                "EOT in IDLE should return to IDLE");
    return 0;
}

static int test_rx_header_triggers_callback(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    make_header_packet(buf, "test.bin", 1234);

    test_setup_rx_stubs();
    mk_ymodem_reset();
    test_capture_start();

    mk_ymodem_rx_put(buf, PACKET_OVERHEAD + PACKET_SIZE);

    test_capture_stop();
    TEST_ASSERT(strcmp(stub_rx_name, "test.bin") == 0,
                "RX header callback should receive filename");
    TEST_ASSERT(stub_rx_size == 1234,
                "RX header callback should receive file size");
    TEST_ASSERT(cap_contains(ACK), "Header should trigger ACK");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_ACK,
                "After header, state should be ACK");
    return 0;
}

static int test_rx_data_packet(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    char data[128];
    memset(data, 0x42, sizeof(data));
    make_data_packet(buf, SOH, 0x01, data, 128);

    /* 先进入 ACK 状态 */
    test_setup_rx_stubs();
    mk_ymodem_reset();

    /* 先喂一个 header 包进入 ACK 状态 */
    {
        char hdr[PACKET_OVERHEAD + PACKET_SIZE];
        make_header_packet(hdr, "data.bin", 512);
        mk_ymodem_rx_put(hdr, PACKET_OVERHEAD + PACKET_SIZE);
    }

    test_capture_start();

    /* 喂数据包 */
    mk_ymodem_rx_put(buf, PACKET_OVERHEAD + PACKET_SIZE);

    test_capture_stop();
    TEST_ASSERT(cap_contains(ACK), "Data packet should trigger ACK");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_ACK,
                "After data, state should remain ACK");
    return 0;
}

static int test_rx_eot_sequence(void)
{
    char buf[PACKET_OVERHEAD + PACKET_SIZE];
    char data[128];
    memset(data, 0x00, sizeof(data)); /* 末尾可用空数据 */
    make_data_packet(buf, SOH, 0x01, data, 128);

    test_setup_rx_stubs();
    mk_ymodem_reset();

    /* 进入 ACK 状态 */
    {
        char hdr[PACKET_OVERHEAD + PACKET_SIZE];
        make_header_packet(hdr, "eot.bin", 128);
        mk_ymodem_rx_put(hdr, PACKET_OVERHEAD + PACKET_SIZE);
    }

    test_capture_start();

    /* 第一次 EOT: 应回复 NAK 并进入 EOT 状态 */
    mk_ymodem_rx_put((char *)"\x04", 1);
    TEST_ASSERT(cap_contains(NAK), "First EOT should trigger NAK");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_EOT,
                "After first EOT, state should be EOT");

    test_cap_len = 0;
    memset(test_cap, 0, sizeof(test_cap));

    /* 第二次 EOT: 应回复 ACK 并回到 IDLE */
    mk_ymodem_rx_put((char *)"\x04", 1);
    TEST_ASSERT(cap_contains(ACK), "Second EOT should trigger ACK");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_IDLE,
                "After second EOT, should return to IDLE");
    TEST_ASSERT(stub_rx_finish_status == YMODEM_OK,
                "RX finish callback should be called with OK");

    test_capture_stop();
    return 0;
}

static int test_rx_can_triggers_error(void)
{
    test_setup_rx_stubs();
    mk_ymodem_reset();
    test_capture_start();

    mk_ymodem_rx_put((char *)"\x18", 1); /* CAN */

    test_capture_stop();
    TEST_ASSERT(cap_contains(CAN), "CAN should trigger CAN response");
    TEST_ASSERT(mk_ymodem_rx_get_state() == YMODEM_RX_IDLE,
                "After CAN, should return to IDLE");
    TEST_ASSERT(stub_rx_finish_status == YMODEM_ERR,
                "RX finish callback should be called with ERR");
    return 0;
}

/* ================================================================
 * 测试用例：TX 状态机
 * ================================================================ */

static int test_tx_receives_c_sends_header(void)
{
    test_setup_tx_stubs("send.bin", 2048);
    mk_ymodem_reset();
    test_capture_start();

    /* 发送方收到 'C' → 应发送头包 */
    mk_ymodem_tx_put((char *)"\x43", 1); /* CNC */

    test_capture_stop();
    TEST_ASSERT(test_cap_len > 5, "TX should send header packet");
    TEST_ASSERT(cap_starts_with((char[]){SOH, '\0', (char)0xFF}),
                "Header should start with SOH + seq(0) + ~seq(0xFF)");
    /* 状态应变为等待 ACK */
    TEST_ASSERT(mk_ymodem_tx_get_state() == YMODEM_TX_IDLE_ACK,
                "After C, TX state should be IDLE_ACK");
    return 0;
}

static int test_tx_can_triggers_error(void)
{
    test_setup_tx_stubs("send.bin", 1024);
    mk_ymodem_reset();
    test_capture_start();

    mk_ymodem_tx_put((char *)"\x18", 1); /* CAN */

    test_capture_stop();
    TEST_ASSERT(cap_contains(CAN), "CAN should trigger CAN response");
    TEST_ASSERT(mk_ymodem_tx_get_state() == YMODEM_TX_IDLE,
                "After CAN, TX should return to IDLE");
    TEST_ASSERT(stub_tx_finish_status == YMODEM_ERR,
                "TX finish callback should be called with ERR");
    return 0;
}

static int test_tx_ack_after_header_enters_data(void)
{
    test_setup_tx_stubs("send.bin", 2048);
    mk_ymodem_reset();

    /* 先进入 IDLE_ACK */
    mk_ymodem_tx_put((char *)"\x43", 1);

    test_capture_start();
    /* 收到 ACK → 应进入 DATA 状态 */
    mk_ymodem_tx_put((char *)"\x06", 1); /* ACK */

    test_capture_stop();
    TEST_ASSERT(mk_ymodem_tx_get_state() == YMODEM_TX_DATA,
                "After ACK to header, should enter DATA state");
    return 0;
}

static int test_tx_data_flow(void)
{
    test_setup_tx_stubs("data.bin", 2048);
    mk_ymodem_reset();

    /* 建立传输 */
    mk_ymodem_tx_put((char *)"\x43", 1); /* C → send header */
    mk_ymodem_tx_put((char *)"\x06", 1); /* ACK header */

    test_capture_start();
    /* 收到 'C' (请求数据) → 应发送数据包 */
    mk_ymodem_tx_put((char *)"\x43", 1);

    test_capture_stop();
    TEST_ASSERT(test_cap_len > 5, "TX should send data packet");
    TEST_ASSERT(mk_ymodem_tx_get_state() == YMODEM_TX_DATA_ACK,
                "After sending data, should be DATA_ACK");
    return 0;
}

static int test_tx_eot_flow(void)
{
    int npackets;
    int i;

    test_setup_tx_stubs("small.bin", 512);
    mk_ymodem_reset();

    /* 建立传输 */
    mk_ymodem_tx_put((char *)"\x43", 1); /* C → header */
    mk_ymodem_tx_put((char *)"\x06", 1); /* ACK header → DATA */

    /*
     * 发送足够的数据包覆盖 512 字节文件。
     * 每个包 YMODEM_DATA_MAX_SIZE 字节 (128 或 1024)。
     *
     * 标准 Ymodem 协议：接收方用 'C' 同时表示"已收到上一包"和
     * "请求下一包"。TX 状态机在 DATA_ACK 收到 CNC 时自行累加 seek，
     * 无需额外发 ACK。
     */
    npackets = (int)((512 + YMODEM_DATA_MAX_SIZE - 1) / YMODEM_DATA_MAX_SIZE);
    for (i = 0; i < npackets - 1; i++)
    {
        mk_ymodem_tx_put((char *)"\x43", 1); /* C → 请求下一数据包 */
    }

    /* 发送最后一个数据包 C，ACK 确认后应触发 EOT */
    mk_ymodem_tx_put((char *)"\x43", 1); /* C → 最后数据包 */

    test_capture_start();
    mk_ymodem_tx_put((char *)"\x06", 1); /* ACK → 应发 EOT */
    TEST_ASSERT(cap_contains(EOT), "Should send EOT after all data");
    TEST_ASSERT(mk_ymodem_tx_get_state() == YMODEM_TX_EOT,
                "After all data, should be EOT");
    test_cap_len = 0;
    memset(test_cap, 0, sizeof(test_cap));

    /* EOT NAK → 重发 EOT */
    mk_ymodem_tx_put((char *)"\x15", 1);
    TEST_ASSERT(cap_contains(EOT), "NAK to EOT should re-send EOT");
    test_cap_len = 0;
    memset(test_cap, 0, sizeof(test_cap));

    /* EOT ACK → 完成 */
    mk_ymodem_tx_put((char *)"\x06", 1);
    TEST_ASSERT(cap_contains(ACK), "ACK to EOT should ACK back");
    TEST_ASSERT(mk_ymodem_tx_get_state() == YMODEM_TX_IDLE,
                "After final ACK, should return to IDLE");
    TEST_ASSERT(stub_tx_finish_status == YMODEM_OK,
                "TX finish callback should be called with OK");

    test_capture_stop();
    return 0;
}

static int test_tx_timeout_sends_c(void)
{
    test_setup_tx_stubs("send.bin", 1024);
    mk_ymodem_reset();
    test_capture_start();

    mk_ymodem_tx_put(NULL, 0);

    test_capture_stop();
    TEST_ASSERT(cap_contains('C'), "TX timeout should send 'C'");
    return 0;
}

/* ================================================================
 * 测试套件注册
 * ================================================================ */

#define TEST_CASE(fn) { #fn, fn }

static test_case_t s_crc_tests[] = {
    TEST_CASE(test_crc16_known),
    TEST_CASE(test_crc16_123456789),
    TEST_CASE(test_crc16_single),
};

static test_case_t s_pac_tests[] = {
    TEST_CASE(test_pac_check_command_ack),
    TEST_CASE(test_pac_check_command_nak),
    TEST_CASE(test_pac_check_command_can),
    TEST_CASE(test_pac_check_command_eot),
    TEST_CASE(test_pac_check_command_cnc),
    TEST_CASE(test_pac_check_mixed_fails),
    TEST_CASE(test_pac_check_data_128_valid),
#if IS_ENABLED(CONFIG_YMODEM_1K_PACKET)
    TEST_CASE(test_pac_check_data_1k_valid),
#else
    TEST_CASE(test_pac_check_1k_disabled),
#endif
    TEST_CASE(test_pac_check_data_bad_crc),
    TEST_CASE(test_pac_check_data_bad_seq),
    TEST_CASE(test_pac_check_unknown_header),
};

static test_case_t s_rx_tests[] = {
    TEST_CASE(test_rx_timeout_sends_c),
    TEST_CASE(test_rx_empty_packet_exits),
    TEST_CASE(test_rx_eot_in_idle_exits),
    TEST_CASE(test_rx_header_triggers_callback),
    TEST_CASE(test_rx_data_packet),
    TEST_CASE(test_rx_eot_sequence),
    TEST_CASE(test_rx_can_triggers_error),
};

static test_case_t s_tx_tests[] = {
    TEST_CASE(test_tx_receives_c_sends_header),
    TEST_CASE(test_tx_can_triggers_error),
    TEST_CASE(test_tx_ack_after_header_enters_data),
    TEST_CASE(test_tx_data_flow),
    TEST_CASE(test_tx_eot_flow),
    TEST_CASE(test_tx_timeout_sends_c),
};

const test_suite_t g_suite_ymodem_crc = {
    .name  = "Ymodem CRC16",
    .tests = s_crc_tests,
    .count = sizeof(s_crc_tests) / sizeof(s_crc_tests[0]),
};

const test_suite_t g_suite_ymodem_pac = {
    .name  = "Ymodem Packet Check",
    .tests = s_pac_tests,
    .count = sizeof(s_pac_tests) / sizeof(s_pac_tests[0]),
};

const test_suite_t g_suite_ymodem_rx = {
    .name  = "Ymodem RX State Machine",
    .tests = s_rx_tests,
    .count = sizeof(s_rx_tests) / sizeof(s_rx_tests[0]),
};

const test_suite_t g_suite_ymodem_tx = {
    .name  = "Ymodem TX State Machine",
    .tests = s_tx_tests,
    .count = sizeof(s_tx_tests) / sizeof(s_tx_tests[0]),
};
