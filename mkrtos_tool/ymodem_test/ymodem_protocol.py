#!/usr/bin/env python3
"""
Ymodem 协议 — 纯 Python 实现

与 mkrtos-lite 内核 ymodem.c 行为精确匹配:
  - CRC16/XMODEM (多项式 0x1021, 初始值 0x0000)
  - 128/1024 字节数据包 (SOH/STX)
  - 头包格式: filename\\0size\\0 + 0x00 填充至 128 字节
  - EOT 双次确认 (NAK → 重发 EOT → ACK)

协议常量与 ymodem.h 保持一致。
"""

import struct
from typing import Tuple, Optional, Callable


# ============================================================================
# 协议常量 (与 ymodem.h 一致)
# ============================================================================
SOH = 0x01       # 128 字节数据包标识
STX = 0x02       # 1024 字节数据包标识
EOT = 0x04       # 传输结束
ACK = 0x06       # 确认应答
NAK = 0x15       # 否定应答 (请求重传)
CAN = 0x18       # 取消传输
CNC = 0x43       # 字符 'C' (发起传输请求)

PACKET_HEADER  = 3    # SOH/STX + seq + ~seq
PACKET_TRAILER = 2    # CRC16 两字节
PACKET_SIZE    = 128  # 128 字节数据负载
PACKET_1K_SIZE = 1024 # 1024 字节数据负载
PACKET_OVERHEAD = PACKET_HEADER + PACKET_TRAILER  # 5 字节

# 超时与重试 (与 ymodem.h YMODEM_TIMEOUT_MS / YMODEM_MAX_ERRORS 一致)
DEFAULT_TIMEOUT = 3.0
MAX_ERRORS = 5

# 文件名/大小字符串限制 (与 ymodem.h 一致)
FILE_NAME_LENGTH = 64
FILE_SIZE_LENGTH = 16


# ============================================================================
# CRC16/XMODEM (与 crc16() 完全一致)
# ============================================================================
def crc16_xmodem(data: bytes) -> int:
    """
    CRC16/XMODEM 校验

    多项式: x^16 + x^12 + x^5 + 1 (0x1021)
    初始值: 0x0000

    已知测试向量:
      crc16(b"")           → 0x0000
      crc16(b"123456789")  → 0x31C3
    """
    crc = 0
    for byte in data:
        crc = crc ^ (byte << 8)
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


# ============================================================================
# 数据包编解码
# ============================================================================

def make_header_packet(filename: str, file_size: int) -> bytes:
    """
    构造 Ymodem 头包 (SOH, seq=0, ~seq=0xFF)

    格式: SOH 0x00 0xFF [filename\\0size\\0 + 0x00 填充至 128] CRC16 MSB LSB
    总大小: 133 字节

    与 ymodem_tx_make_pac_header() 行为一致。
    """
    # 构建数据区: filename\0size\0 + 0x00 填充
    header_data = filename.encode('ascii', errors='replace') + b'\x00'
    header_data += str(file_size).encode('ascii') + b'\x00'

    if len(header_data) > PACKET_SIZE:
        raise ValueError(f"Header too long: {len(header_data)} > {PACKET_SIZE}")

    # 0x00 填充至 128 字节
    data = header_data.ljust(PACKET_SIZE, b'\x00')

    # 包头 + CRC
    crc = crc16_xmodem(data)
    packet = bytes([SOH, 0x00, 0xFF]) + data + bytes([(crc >> 8) & 0xFF, crc & 0xFF])
    return packet


def make_data_packet(seq: int, data: bytes) -> bytes:
    """
    构造 Ymodem 数据包

    - 数据 <= 128 字节 → SOH 包 (总 133 字节)
    - 数据 <= 1024 字节 → STX 包 (总 1029 字节)

    seq 自动模 256，~seq 自动计算。

    与 ymodem_tx_make_pac_data() 行为一致。
    """
    seq = seq & 0xFF
    seq_comp = (~seq) & 0xFF

    if len(data) <= PACKET_SIZE:
        pac_type = SOH
        pac_size = PACKET_SIZE
    else:
        pac_type = STX
        pac_size = PACKET_1K_SIZE

    # 数据填充 (用 0x1A Ctrl-Z 填充不足部分，与内核一致)
    padded = data.ljust(pac_size, b'\x1A')[:pac_size]

    crc = crc16_xmodem(padded)
    packet = bytes([pac_type, seq, seq_comp]) + padded + bytes([(crc >> 8) & 0xFF, crc & 0xFF])
    return packet


def make_empty_termination() -> bytes:
    """
    构造空终止包 (SOH, seq=0, 全零数据区)

    用于批次结束信号。
    总大小: 133 字节
    """
    data = b'\x00' * PACKET_SIZE
    crc = crc16_xmodem(data)
    packet = bytes([SOH, 0x00, 0xFF]) + data + bytes([(crc >> 8) & 0xFF, crc & 0xFF])
    return packet


def parse_packet(packet: bytes) -> Tuple[int, int, bytes]:
    """
    解析 Ymodem 数据包

    返回 (type, seq, data)
      type: SOH/STX/EOT/ACK/NAK/CAN/CNC (对于控制字符, seq=0, data=b'')
      seq:  包序号 (对于控制字符, 为 0)
      data: 数据区 (对于控制字符, 为空)

    如果 CRC 校验失败或序号补码错误，抛出 ValueError。

    与 ymodem_pac_check() 行为一致。
    """
    if not packet:
        raise ValueError("Empty packet")

    first_byte = packet[0]

    # 控制字符包 (所有字节相同即为指令包)
    if first_byte in (EOT, ACK, NAK, CAN, CNC):
        if all(b == first_byte for b in packet):
            return (first_byte, 0, b'')
        raise ValueError(f"Mixed control bytes starting with 0x{first_byte:02X}")

    # 数据包 (SOH 或 STX)
    if first_byte not in (SOH, STX):
        raise ValueError(f"Unknown packet type: 0x{first_byte:02X}")

    data_size = PACKET_SIZE if first_byte == SOH else PACKET_1K_SIZE
    expected_len = PACKET_OVERHEAD + data_size

    if len(packet) < expected_len:
        raise ValueError(f"Packet too short: {len(packet)} < {expected_len}")

    seq = packet[1]
    seq_comp = packet[2]

    # 序号补码校验
    if ((seq + seq_comp) & 0xFF) != 0xFF:
        raise ValueError(f"Sequence complement mismatch: seq=0x{seq:02X}, ~seq=0x{seq_comp:02X}")

    data = packet[PACKET_HEADER:PACKET_HEADER + data_size]

    # CRC 校验
    actual_crc = crc16_xmodem(data)
    expected_crc = (packet[PACKET_HEADER + data_size] << 8) | packet[PACKET_HEADER + data_size + 1]

    if actual_crc != expected_crc:
        raise ValueError(f"CRC mismatch: got 0x{actual_crc:04X}, expected 0x{expected_crc:04X}")

    return (first_byte, seq, data)


def is_empty_packet(data: bytes) -> bool:
    """检查数据区是否为全零 (空包) — 与 ymodem_pac_is_empty() 一致"""
    return all(b == 0x00 for b in data)


# ============================================================================
# I/O 抽象层
# ============================================================================

class YmodemIO:
    """
    Ymodem 协议 I/O 抽象接口

    使用者需实现 read_byte / write_byte / read / write 方法。
    这样 YmodemSender/YmodemReceiver 不依赖 socket 实现。
    """

    def read_byte(self, timeout: float = DEFAULT_TIMEOUT) -> Optional[int]:
        """读取单个字节，超时返回 None"""
        raise NotImplementedError

    def write_byte(self, b: int) -> None:
        """写入单个字节"""
        raise NotImplementedError

    def read(self, n: int, timeout: float = DEFAULT_TIMEOUT) -> bytes:
        """读取 n 个字节，超时返回已读取的部分"""
        raise NotImplementedError

    def write(self, data: bytes) -> None:
        """写入字节序列"""
        raise NotImplementedError

    def flush_input(self) -> None:
        """清空输入缓冲区 (非阻塞读取所有可用数据并丢弃)"""
        raise NotImplementedError


# ============================================================================
# 协议状态机
# ============================================================================

class YmodemSender:
    """
    Ymodem 发送方 (主机 → 设备)

    驱动文件发送协议:
      等 'C' → 发头包 → 等 ACK → 发数据包 → 等 ACK → ...
      → 发 EOT → 等 NAK → 再发 EOT → 等 ACK → 完成

    与 mk_ymodem_run_rx() 对端设备的接收行为匹配。
    """

    def __init__(self, io: YmodemIO):
        self._io = io
        self._timeout = DEFAULT_TIMEOUT
        self._use_1k = False  # 默认只用 128 字节包 (兼容未开启 CONFIG_YMODEM_1K_PACKET 的设备)

    def set_timeout(self, timeout: float):
        self._timeout = timeout

    def set_use_1k(self, use_1k: bool):
        """设置是否使用 1024 字节数据包 (需要设备启用 CONFIG_YMODEM_1K_PACKET)"""
        self._use_1k = use_1k

    def send(self, filename: str, data: bytes,
             progress_cb: Optional[Callable[[int, int], None]] = None) -> bool:
        """
        发送文件到设备

        Args:
            filename: 文件名 (设备侧存储名)
            data:     文件数据
            progress_cb: 进度回调 (sent_bytes, total_bytes)

        Returns:
            True 表示成功
        """
        file_size = len(data)

        # Step 1: 等待接收方发送 'C' (握手请求)
        if not self._wait_for_byte(CNC):
            print("[YmodemSender] Timeout waiting for initial 'C'")
            return False

        # Step 2: 发送头包 (文件名 + 大小)
        header = make_header_packet(filename, file_size)
        self._io.write(header)

        # Step 3: 等待 ACK (消费后续 'C')
        if not self._wait_for_byte(ACK):
            print("[YmodemSender] Timeout waiting for ACK after header")
            return False
        self._io.flush_input()  # 消费后续 'C'

        # Step 4: 发送数据包
        seq = 1
        offset = 0

        data_size = PACKET_1K_SIZE if self._use_1k else PACKET_SIZE
        while offset < file_size:
            chunk_size = min(data_size, file_size - offset)
            chunk = data[offset:offset + chunk_size]

            packet = make_data_packet(seq, chunk)
            self._io.write(packet)

            # 等待 ACK
            if not self._wait_for_byte(ACK):
                print(f"[YmodemSender] Timeout waiting for ACK at offset {offset}")
                return False
            self._io.flush_input()  # 消费后续 'C'

            offset += chunk_size
            seq = (seq + 1) & 0xFF

            if progress_cb:
                progress_cb(offset, file_size)

        # Step 5: 发送 EOT (传输结束)
        self._io.write_byte(EOT)

        # 等待 NAK (设备收到第一个 EOT 后发送 NAK)
        if not self._wait_for_byte(NAK):
            print("[YmodemSender] Timeout waiting for NAK after first EOT")
            return False

        # Step 6: 重发 EOT
        self._io.write_byte(EOT)

        # 等待 ACK (设备收到第二个 EOT 后发送 ACK)
        if not self._wait_for_byte(ACK):
            print("[YmodemSender] Timeout waiting for ACK after second EOT")
            return False

        # 设备在此时已经完成 (状态机回到 IDLE, mk_ymodem_run_rx 返回)
        return True

    def _wait_for_byte(self, expected: int) -> bool:
        """等待特定字节，忽略其他字节 (但消费它们)"""
        deadline = __import__('time').time() + self._timeout
        while __import__('time').time() < deadline:
            b = self._io.read_byte(timeout=0.1)
            if b is None:
                continue
            if b == expected:
                return True
            # 其他字节: 可能是设备发送了多次 'C' 或 ACK+'C' 残留
        return False


class YmodemReceiver:
    """
    Ymodem 接收方 (设备 → 主机)

    驱动文件接收协议:
      发 'C' → 收头包 → 发 ACK → 发 'C' → 收数据包 → 发 'C' → ...
      → 收 EOT → 发 NAK → 收 EOT → 发 ACK → 完成

    与 mk_ymodem_run_tx() 对端设备的发送行为匹配。

    注意: 设备在收到第二个 EOT 的 ACK 后立即完成 (状态机回到 IDLE,
    mk_ymodem_run_tx 返回), 不会发送空终止包。主机侧收到第二个 EOT
    并发送 ACK 后应直接返回。
    """

    def __init__(self, io: YmodemIO):
        self._io = io
        self._timeout = DEFAULT_TIMEOUT
        self._max_retries = MAX_ERRORS

    def set_timeout(self, timeout: float):
        self._timeout = timeout

    def receive(self,
                progress_cb: Optional[Callable[[int, int], None]] = None
                ) -> Tuple[Optional[str], Optional[bytes]]:
        """
        从设备接收文件

        Returns:
            (filename, data) 或 (None, None) 表示失败
        """
        # ---- Phase 1: 握手, 接收头包 ----
        filename, file_size, header_data = self._phase_handshake()
        if filename is None:
            return (None, None)

        # ---- Phase 2: 接收数据 ----
        received = self._phase_receive_data(file_size, progress_cb)
        if received is None:
            return (None, None)

        # ---- Phase 3: EOT 握手 ----
        if not self._phase_eot():
            return (None, None)

        # 截断至实际文件大小 (最后一个数据包可能填充了 0x1A)
        received = received[:file_size] if file_size > 0 else received
        return (filename, bytes(received))

    def _phase_handshake(self) -> Tuple[Optional[str], int, bytes]:
        """握手阶段: 发送 'C', 接收并解析头包"""
        retries = 0
        while retries < self._max_retries:
            self._io.write_byte(CNC)
            packet = self._read_packet_raw()
            if packet is not None:
                break
            retries += 1

        if packet is None:
            print("[YmodemReceiver] Timeout waiting for header packet")
            return (None, 0, b'')

        ptype, seq, data = parse_packet(packet)

        if ptype not in (SOH, STX):
            print(f"[YmodemReceiver] Expected SOH/STX header, got 0x{ptype:02X}")
            return (None, 0, b'')

        if is_empty_packet(data):
            print("[YmodemReceiver] Received empty header (no file)")
            self._io.write_byte(ACK)
            return (None, 0, b'')

        # 解析文件名和大小
        # MKRTOS 内核 TX 格式: filename\0<zeros>...<size>\0... (u32_to_str 右对齐)
        # 标准 Ymodem 格式:       filename\0size\0... (size 紧接 filename)
        null_pos = data.find(b'\x00')
        if null_pos < 0:
            print("[YmodemReceiver] Invalid header: no null byte")
            return (None, 0, b'')

        filename = data[:null_pos].decode('ascii', errors='replace')

        # 从剩余数据中提取文件大小 (跳过前导零，取最后的数字)
        rest = data[null_pos + 1:]
        size_bytes = rest.rstrip(b'\x00').lstrip(b'\x00')
        file_size_str = size_bytes.decode('ascii', errors='replace').strip()
        try:
            file_size = int(file_size_str) if file_size_str else 0
        except ValueError:
            file_size = 0

        return (filename, file_size, data)

    def _phase_receive_data(self, file_size: int,
                            progress_cb: Optional[Callable[[int, int], None]] = None
                            ) -> Optional[bytearray]:
        """数据接收阶段: ACK 头包, 然后用 'C' 请求每一数据包"""

        # 确认头包
        self._io.write_byte(ACK)
        # 请求第一个数据包
        self._io.write_byte(CNC)

        received = bytearray()
        retries = 0

        while retries < self._max_retries:
            packet = self._read_packet_raw()
            if packet is None:
                retries += 1
                # 超时: 重新发送 'C' 请求数据
                self._io.write_byte(CNC)
                continue

            ptype, seq, data = parse_packet(packet)
            retries = 0  # 收到有效包，重置重试计数

            if ptype in (SOH, STX):
                # 数据包: 累积数据, 请求下一包
                received.extend(data)
                if progress_cb:
                    progress_cb(len(received), file_size)
                self._io.write_byte(CNC)
                continue

            elif ptype == EOT:
                # 进入 EOT 阶段
                return received

            elif ptype == CAN:
                print("[YmodemReceiver] Device cancelled transfer")
                return None

            else:
                # 意外响应 (ACK/NAK 等): 发送 'C' 继续
                self._io.write_byte(CNC)

        print("[YmodemReceiver] Too many retries during data phase")
        return None

    def _phase_eot(self) -> bool:
        """EOT 确认阶段: NAK → 等第二个 EOT → ACK → 完成"""

        # 发送 NAK (请求重发 EOT)
        self._io.write_byte(NAK)

        # 等待第二个 EOT
        retries = 0
        while retries < 3:
            packet = self._read_packet_raw()
            if packet is None:
                retries += 1
                self._io.write_byte(NAK)
                continue

            ptype, _, _ = parse_packet(packet)

            if ptype == EOT:
                # 第二个 EOT 收到, 发送 ACK 完成
                self._io.write_byte(ACK)
                # 设备在收到此 ACK 后完成 (状态机 → IDLE, mk_ymodem_run_tx 返回)
                # 不需要再等待空终止包
                return True

            if ptype in (SOH, STX):
                # 可能是设备发完了 EOT 后又发了数据 (意外情况)
                # 忽略, 继续等 EOT
                retries += 1
                self._io.write_byte(NAK)
                continue

            # 其他意外响应
            retries += 1
            self._io.write_byte(NAK)

        print("[YmodemReceiver] Timeout waiting for second EOT")
        return False

    def _read_packet_raw(self) -> Optional[bytes]:
        """
        从 I/O 读取一个完整 Ymodem 数据包 (不在超时时发送 'C')

        行为与 mk_ymodem_read_packet() 一致:
          - 读首字节识别包类型
          - SOH → 读 133 字节
          - STX → 读 1029 字节
          - 控制字符 → 尝试读取更多相同字节
          - 超时返回 None (调用者决定如何重试)
        """
        first = self._io.read_byte(timeout=self._timeout)
        if first is None:
            return None

        if first in (EOT, ACK, NAK, CAN, CNC):
            # 控制字符: 如果设备发送了多个相同字节，全部读取
            result = bytes([first])
            while True:
                b = self._io.read_byte(timeout=0.05)
                if b == first:
                    result += bytes([b])
                else:
                    break
            return result

        elif first in (SOH, STX):
            data_size = PACKET_SIZE if first == SOH else PACKET_1K_SIZE
            total = PACKET_OVERHEAD + data_size
            remaining = total - 1  # 剩余: header(seq+~seq, 2字节) + data + crc(2字节)
            rest = self._io.read(remaining, timeout=self._timeout)
            if len(rest) < remaining:
                print(f"[YmodemReceiver] Incomplete data packet: got {len(rest) + 1}/{total}")
                return None
            return bytes([first]) + rest

        else:
            # 未知首字节 (可能是 shell 输出等): 忽略
            return None


# ============================================================================
# 内嵌单元测试
# ============================================================================

def _run_selftest():
    """内嵌单元测试 — python3 ymodem_protocol.py 时运行"""
    import sys
    passed = 0
    failed = 0

    def check(name, condition, detail=""):
        nonlocal passed, failed
        if condition:
            passed += 1
            print(f"  PASS  {name}")
        else:
            failed += 1
            print(f"  FAIL  {name}  {detail}")

    print("=== CRC16/XMODEM ===")
    check("crc16_empty", crc16_xmodem(b"") == 0x0000)
    check("crc16_known_vector", crc16_xmodem(b"123456789") == 0x31C3)
    check("crc16_single_byte", crc16_xmodem(b"A") != 0)

    print("\n=== Packet Encode/Decode ===")

    # Header packet
    hdr = make_header_packet("test.bin", 1024)
    check("header_size", len(hdr) == 133, f"got {len(hdr)}")
    check("header_soh", hdr[0] == SOH)
    check("header_seq0", hdr[1] == 0x00)
    check("header_seq0_comp", hdr[2] == 0xFF)

    ptype, seq, data = parse_packet(hdr)
    check("header_parse_type", ptype == SOH)
    check("header_parse_seq", seq == 0)
    check("header_contains_filename", b"test.bin" in data)
    check("header_contains_size", b"1024" in data)

    # Data packet (128 bytes)
    test_text = b"Hello, Ymodem!"
    small_data = test_text + b"\x00" * (128 - len(test_text))
    dpkt = make_data_packet(1, small_data[:128])
    check("data128_size", len(dpkt) == 133, f"got {len(dpkt)}")
    check("data128_soh", dpkt[0] == SOH)
    check("data128_seq1", dpkt[1] == 0x01)
    check("data128_seq1_comp", dpkt[2] == 0xFE)

    ptype2, seq2, data2 = parse_packet(dpkt)
    check("data128_parse_type", ptype2 == SOH)
    check("data128_parse_seq", seq2 == 1)
    check("data128_parse_data_match", data2[:len(test_text)] == test_text)

    # Data packet (1024 bytes)
    big_data = bytes(range(256)) * 4  # 1024 bytes
    dpkt3 = make_data_packet(2, big_data)
    check("data1k_size", len(dpkt3) == 1029, f"got {len(dpkt3)}")
    check("data1k_stx", dpkt3[0] == STX)

    ptype3, seq3, data3 = parse_packet(dpkt3)
    check("data1k_parse_type", ptype3 == STX)
    check("data1k_parse_seq", seq3 == 2)
    check("data1k_parse_data_match", data3 == big_data)

    # Bad CRC detection
    corrupted = bytearray(dpkt)
    corrupted[-1] ^= 0xFF  # flip last CRC byte
    try:
        parse_packet(bytes(corrupted))
        check("bad_crc_detected", False, "should have raised ValueError")
    except ValueError:
        check("bad_crc_detected", True)

    # Bad sequence complement detection
    corrupted2 = bytearray(dpkt)
    corrupted2[2] = 0x00  # break complement
    try:
        parse_packet(bytes(corrupted2))
        check("bad_seq_detected", False, "should have raised ValueError")
    except ValueError:
        check("bad_seq_detected", True)

    # Empty termination packet
    term = make_empty_termination()
    check("term_size", len(term) == 133)
    check("term_is_empty", is_empty_packet(term[PACKET_HEADER:PACKET_HEADER+PACKET_SIZE]))

    print(f"\n=== Result: {passed} passed, {failed} failed ===")
    return failed == 0


if __name__ == "__main__":
    ok = _run_selftest()
    exit(0 if ok else 1)
