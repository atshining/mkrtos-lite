# Ymodem 文件传输协议

## 概述

Ymodem 是 Xmodem 协议的改进版本，支持批量文件传输、1024 字节数据包和 CRC16 校验。MKRTOS-Lite 实现了完整的 Ymodem 发送/接收功能，通过串口进行文件传输。

## 架构

```
┌─────────────────────────┐      ┌──────────────────────────────┐
│  Shell (ymodem rx/tx)   │      │  ymodem.c (协议核心)          │
│  shell_port.c           │ ───→ │  - RX/TX 状态机               │
│  - 挂起/恢复 console     │      │  - CRC16 校验                 │
│  - 结果反馈              │      │  - 包构造/解析 (SOH/STX)       │
└─────────────────────────┘      │  - VFS 回调 (文件读写)        │
                                 │  - console_raw API (串口 I/O) │
                                 └──────────────┬───────────────┘
                                                │
                              ┌─────────────────┴─────────────────┐
                              │  console.c                        │
                              │  - mk_console_putc_raw()          │
                              │  - mk_console_write_raw()         │
                              │  - mk_console_suspend/resume()    │
                              └─────────────────┬─────────────────┘
                                                │
                              ┌─────────────────┴─────────────────┐
                              │  chardev (UART)                   │
                              │  - mk_chardev_read()              │
                              │  - mk_chardev_ioctl()             │
                              └───────────────────────────────────┘
```

## 协议常量

| 常量 | 值 | 说明 |
|------|-----|------|
| SOH | 0x01 | 128 字节数据包标识 |
| STX | 0x02 | 1024 字节数据包标识 (需启用 `CONFIG_YMODEM_1K_PACKET`) |
| EOT | 0x04 | 传输结束 |
| ACK | 0x06 | 确认应答 |
| NAK | 0x15 | 否定应答 (请求重传) |
| CAN | 0x18 | 取消传输 |
| CNC | 0x43 | 字符 'C' (接收方发起传输请求) |

**包格式:**

```
SOH/STX (1B) | seq (1B) | ~seq (1B) | data (128/1024B) | CRC16 MSB (1B) | CRC16 LSB (1B)
```

- SOH 包: 3 + 128 + 2 = 133 字节
- STX 包: 3 + 1024 + 2 = 1029 字节

**头包格式 (第一个数据包):**

```
data = "filename\0size\0" + padding (0x00 填充至 128 字节)
```

**CRC16/XMODEM:** 多项式 0x1021，初始值 0x0000，仅校验数据区。

## 配置选项

| 配置 | 依赖 | 说明 |
|------|------|------|
| `CONFIG_YMODEM` | - | 启用 Ymodem 协议，添加 `ymodem rx\|tx` shell 命令 |
| `CONFIG_YMODEM_1K_PACKET` | CONFIG_YMODEM | 启用 1024 字节数据包支持 (STX) |

## Shell 命令

```
ymodem rx                 从串口接收文件，保存到当前工作目录
ymodem rx <filepath>      指定目标文件路径
ymodem tx <filepath>      通过串口发送本地文件
```

传输期间 console 被挂起 (`mk_console_suspend`)，串口由 Ymodem 协议独占。传输完成后恢复 console 并打印结果:

```
Ymodem receive: SUCCESS
Ymodem send: SUCCESS
```

## API 参考

### 传输循环 API (推荐使用)

```c
// 执行完整的接收流程 (自动管理 VFS 回调)
int mk_ymodem_run_rx(mk_chardev_t *uart);

// 执行完整的发送流程 (需先用 mk_ymodem_tx_set_file 设置文件)
int mk_ymodem_run_tx(mk_chardev_t *uart);
```

### 回调注册

```c
void mk_ymodem_set_rx_callbacks(ymodem_rx_header_fn header,
                                ymodem_rx_pac_get_fn pac,
                                ymodem_rx_finish_fn finish);

void mk_ymodem_set_tx_callbacks(ymodem_tx_header_fn header,
                                ymodem_tx_pac_get_fn pac,
                                ymodem_tx_finish_fn finish);
```

### 文件配置

```c
int  mk_ymodem_tx_set_file(const char *fil_nm);  // 设置发送文件
void mk_ymodem_set_rx_path(const char *path);    // 设置接收目录
```

### 状态查询

```c
mk_ymodem_rx_state_t mk_ymodem_rx_get_state(void);
mk_ymodem_tx_state_t mk_ymodem_tx_get_state(void);
void mk_ymodem_reset(void);
```

## 传输协议流程

### 接收 (RX) — 主机发送, 设备接收

```
Host (Python/lrzsz)                    Device (mkrtos-lite)
────────────────────                   ────────────────────
                                       ← 'C' (握手请求)
→ SOH 00 FF [filename\0size\0...] CRC
                                       ← ACK + 'C'
→ STX/SOH 01 FE [data] CRC
                                       ← ACK + 'C'
→ STX/SOH 02 FD [data] CRC
                                       ← ACK + 'C'
  ... (重复直到所有数据发送完毕) ...
→ EOT
                                       ← NAK
→ EOT
                                       ← ACK (完成)
```

### 发送 (TX) — 设备发送, 主机接收

```
Host (Python/lrzsz)                    Device (mkrtos-lite)
────────────────────                   ────────────────────
→ 'C' (握手请求)
                                       ← SOH 00 FF [filename\0size\0...] CRC
→ ACK
→ 'C'
                                       ← STX/SOH 01 FE [data] CRC
→ 'C' (ACK + 请求下一包)
                                       ← STX/SOH 02 FD [data] CRC
  ... (重复直到所有数据发送完毕) ...
                                       ← EOT
→ NAK
                                       ← EOT
→ ACK (完成)
```

---

## 测试

### 1. 单元测试 (内核内)

**路径:** `mkrtos_knl/test/test_ymodem.c`

在内核中通过 shell 命令 `test` 运行 (需启用 `CONFIG_KNL_TEST`):

```
mkrtos-dev:/$ test
```

测试覆盖:
- **CRC16 计算:** 空数据、标准测试向量 "123456789" (CRC = 0x31C3)、单字节
- **数据包检查:** ACK/NAK/CAN/EOT/CNC 指令检测、SOH/STX 数据包 CRC 校验、序号补码验证
- **RX 状态机:** 握手、头包解析、数据包接收、EOT 双次确认、CAN 取消、超时重试
- **TX 状态机:** 'C' 触发、头包构造、数据包发送、EOT 流程、CAN 取消

### 2. Python 协议层单元测试 (主机侧)

**路径:** `mkrtos_tool/ymodem_test/ymodem_protocol.py`

不依赖 QEMU，直接运行:

```bash
python3 mkrtos_tool/ymodem_test/ymodem_protocol.py
```

输出:

```
=== CRC16/XMODEM ===
  PASS  crc16_empty
  PASS  crc16_known_vector
  PASS  crc16_single_byte

=== Packet Encode/Decode ===
  PASS  header_size
  PASS  header_soh
  PASS  data128_parse_data_match
  PASS  data1k_parse_data_match
  PASS  bad_crc_detected
  PASS  bad_seq_detected
  ...

=== Result: 27 passed, 0 failed ===
```

测试覆盖:
- CRC16/XMODEM 已知向量
- 头包/数据包编解码往返
- CRC 损坏检测
- 序号补码错误检测
- 空终止包构造

### 3. 端到端网络集成测试 (QEMU + TCP)

**路径:** `mkrtos_tool/ymodem_test/qemu_ymodem_test.py`

通过 QEMU 串口 TCP 重定向进行真实文件传输测试。

#### 架构

```
┌──────────────────────────────────────────────────────────────┐
│                        Host (Linux)                          │
│  ┌──────────────────────┐    ┌─────────────────────────────┐ │
│  │  QEMU (netduino2)    │    │  Python Test Script         │ │
│  │                      │    │  ┌─────────────────────────┐ │ │
│  │  UART0 ──TCP─────────┼────┼──│ TCP Server              │ │ │
│  │  (QEMU 作为 TCP      │    │  ├─────────────────────────┤ │ │
│  │   客户端连接过来)     │    │  │ ShellInteraction        │ │ │
│  │                      │    │  │ (提示符检测、命令发送)   │ │ │
│  │                      │    │  ├─────────────────────────┤ │ │
│  │                      │    │  │ Ymodem Protocol         │ │ │
│  │                      │    │  │ (YmodemSender/Receiver) │ │ │
│  └──────────────────────┘    │  └─────────────────────────┘ │ │
│                               └─────────────────────────────┘ │
└──────────────────────────────────────────────────────────────┘
```

#### 运行方式

**一键运行 (推荐):**

```bash
# 完整流程: 编译 → 启动 QEMU → 运行测试 → 清理
./mkrtos_script/test_ymodem_net.sh --build

# 跳过编译 (使用已有 kernel.img)
./mkrtos_script/test_ymodem_net.sh

# 指定端口
./mkrtos_script/test_ymodem_net.sh --port 12346
```

**手动运行:**

```bash
# Python 脚本自动管理 QEMU 生命周期
python3 mkrtos_tool/ymodem_test/qemu_ymodem_test.py \
    --port 12345 \
    --kernel mkrtos_img/out/kernel.img
```

**独立启动 QEMU 手动测试:**

```bash
# 终端 1: 启动 TCP 监听
nc -l 127.0.0.1 12345

# 终端 2: 启动 QEMU (连接终端 1 的 TCP 端口)
./mkrtos_script/run_m3_network.sh 12345
```

#### 测试场景

| 测试 | 数据量 | 验证点 |
|------|--------|--------|
| `send_small_128B` | 128 字节 | SOH 包路径，设备 SUCCESS 消息 |
| `send_large_10KB` | 10240 字节 | 多包序列号回绕 (80 个 SOH 包)，设备 SUCCESS 消息 |
| `roundtrip` | ~2.3KB | 发送 → VFS 存储 → 接收回传 → 逐字节比对 |

#### 预期输出

```
============================================================
  MKRTOS Ymodem Network Integration Test
============================================================

[Setup] Starting TCP server...
[Setup] Starting QEMU...
[Setup] Waiting for QEMU to connect...
[Setup] Shell ready.

--- send_small_128B ---
  [send] Sending 128 bytes as 'ymodem_small.bin'...
  [send] Device confirmed: SUCCESS
  [PASS] send_small_128B

--- send_large_10KB ---
  [send] Sending 10240 bytes as 'ymodem_large.bin'...
  [send] Device confirmed: SUCCESS
  [PASS] send_large_10KB

--- roundtrip ---
  [roundtrip] Step 1: sending 2300 bytes...
  [send] Device confirmed: SUCCESS
  [roundtrip] Step 2: requesting device to send back...
  [recv] Received '/ymodem_roundtrip.bin', 2304 bytes
  [roundtrip] Data match: first 2300 bytes identical (Ymodem padding: +4 bytes)
  [PASS] roundtrip

============================================================
  Test Results Summary
============================================================
  [PASS] send_small_128B
  [PASS] send_large_10KB
  [PASS] roundtrip

  Total: 3 passed, 0 failed
============================================================
```

### 4. 文件结构

```
mkrtos_knl/
  inc/knl/ymodem.h             # 协议头文件 (常量、API、回调类型)
  src/drv/ymodem.c             # 协议实现 (状态机、CRC16、包构造/解析)
  test/test_ymodem.c           # 内核内单元测试 (4 套件, 28 用例)

mkrtos_tool/ymodem_test/
  __init__.py                  # 包初始化
  ymodem_protocol.py           # Python 协议实现 (27 自测)
  qemu_ymodem_test.py          # QEMU 网络集成测试驱动 (3 场景)

mkrtos_script/
  run_m3_network.sh            # QEMU 网络启动脚本 (TCP 客户端模式)
  test_ymodem_net.sh           # 端到端一键编排脚本
```

## 技术债务

| 项目 | 严重程度 | 说明 |
|------|----------|------|
| 全局状态变量 | 低 | `ym_rx_status`/`ym_tx_status` 为全局变量，不支持并发传输 (嵌入式单串口场景暂无影响) |
| 初始握手 | 低 | `mk_ymodem_run_rx` 初始仅发单个 'C'，非标准规范的持续握手模式；低速/高延迟链路可能连接失败 |
| 文件名限制 | 低 | `YMODEM_FILE_NAME_LENGTH` 硬编码 64 字节，不可配置 |
| 1K 包未默认启用 | 中 | `CONFIG_YMODEM_1K_PACKET` 默认关闭，大文件传输效率低 (80 个 SOH 包 vs 10 个 STX 包) |
| 包缓冲固定 | 中 | 接收缓冲 `ym_packet_buf` 固定 `YMODEM_MAX_PACKET` 大小，未启用 1K 配置时无法处理 STX 包 |
| RX 和 TX 不隔离 | 中 | 全局文件描述符 `ym_rx_fd`/`ym_tx_fd` 共享，同时进行收发会导致状态混乱 |
