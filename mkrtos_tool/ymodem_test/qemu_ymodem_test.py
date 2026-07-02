#!/usr/bin/env python3
"""
QEMU Ymodem 网络测试驱动

架构:
  Python 启动 TCP 服务器 → QEMU 作为客户端连接 → 通过此连接进行
  Shell 交互 + Ymodem 协议通信。

用法:
  python3 qemu_ymodem_test.py --port 12345 [--qemu-path <path>] [--kernel <path>]
"""

import socket
import time
import sys
import argparse
import os
import subprocess
import threading
from typing import Optional

# 将父目录加入路径以导入 ymodem_protocol
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ymodem_protocol import (
    YmodemSender, YmodemReceiver, YmodemIO,
    SOH, STX, EOT, ACK, NAK, CAN, CNC,
    DEFAULT_TIMEOUT,
)


# ============================================================================
# Socket I/O 实现
# ============================================================================

class SocketYmodemIO(YmodemIO):
    """基于 TCP socket 的 Ymodem I/O 实现"""

    def __init__(self, sock: socket.socket):
        self._sock = sock

    def read_byte(self, timeout: float = DEFAULT_TIMEOUT) -> Optional[int]:
        """读取单个字节，超时返回 None"""
        self._sock.settimeout(timeout)
        try:
            data = self._sock.recv(1)
            return data[0] if data else None
        except socket.timeout:
            return None

    def write_byte(self, b: int) -> None:
        """写入单个字节"""
        self._sock.sendall(bytes([b]))

    def read(self, n: int, timeout: float = DEFAULT_TIMEOUT) -> bytes:
        """读取 n 个字节，超时返回已读取的部分"""
        self._sock.settimeout(timeout)
        result = bytearray()
        remaining = n
        deadline = time.time() + timeout
        try:
            while remaining > 0:
                now = time.time()
                if now >= deadline:
                    break
                self._sock.settimeout(deadline - now)
                chunk = self._sock.recv(remaining)
                if not chunk:
                    break
                result.extend(chunk)
                remaining -= len(chunk)
        except socket.timeout:
            pass
        return bytes(result)

    def write(self, data: bytes) -> None:
        """写入字节序列"""
        self._sock.sendall(data)

    def flush_input(self) -> None:
        """非阻塞读取并丢弃所有可用数据"""
        self._sock.settimeout(0.001)
        try:
            while True:
                data = self._sock.recv(4096)
                if not data:
                    break
        except (socket.timeout, BlockingIOError):
            pass


# ============================================================================
# Shell 交互
# ============================================================================

class ShellInteraction:
    """
    通过 TCP 串口与 MKRTOS shell 交互

    Shell 提示符格式: mkrtos-dev:/$  (username:path$ )
    通过检测 "$ " 来识别提示符。
    """

    PROMPT_SUFFIX = b"$ "

    def __init__(self, io: SocketYmodemIO):
        self._io = io

    def wait_for_prompt(self, timeout: float = 10.0) -> bool:
        """
        等待 shell 提示符出现

        Returns:
            True 如果检测到提示符
        """
        accumulated = b""
        self._io._sock.settimeout(0.1)
        deadline = time.time() + timeout

        while time.time() < deadline:
            try:
                chunk = self._io._sock.recv(4096)
                if not chunk:
                    time.sleep(0.05)
                    continue
                accumulated += chunk
                if self.PROMPT_SUFFIX in accumulated:
                    return True
            except socket.timeout:
                continue

        return self.PROMPT_SUFFIX in accumulated

    def send_command(self, cmd: str) -> bool:
        """
        发送 shell 命令并消费回显

        发送命令后等待回显完成 (检测到 50ms 静默表示回显结束)。
        """
        full_cmd = (cmd + "\r\n").encode('ascii')
        self._io.write(full_cmd)

        cmd_bytes = cmd.encode('ascii')
        min_echo = len(cmd_bytes)
        received = b""
        silence_count = 0
        max_silence = 5  # 5 * 10ms = 50ms

        self._io._sock.settimeout(0.01)

        while silence_count < max_silence:
            try:
                chunk = self._io._sock.recv(1024)
                if chunk:
                    received += chunk
                    silence_count = 0
                else:
                    silence_count += 1
            except socket.timeout:
                silence_count += 1

        return cmd_bytes in received or len(received) >= min_echo

    def expect(self, pattern: bytes, timeout: float = 5.0) -> Optional[bytes]:
        """
        等待特定字节模式出现

        Returns:
            包含 pattern 在内的所有已接收数据，超时返回 None
        """
        accumulated = b""
        self._io._sock.settimeout(0.1)
        deadline = time.time() + timeout

        while time.time() < deadline:
            try:
                chunk = self._io._sock.recv(4096)
                if not chunk:
                    time.sleep(0.05)
                    continue
                accumulated += chunk
                if pattern in accumulated:
                    return accumulated
            except socket.timeout:
                continue

        return None

    def read_until_prompt(self, timeout: float = 10.0) -> Optional[bytes]:
        """读取所有输出直到下一个 shell 提示符"""
        return self.expect(self.PROMPT_SUFFIX, timeout)


# ============================================================================
# QEMU 进程管理
# ============================================================================

class QemuManager:
    """管理 QEMU 子进程的启动和停止"""

    def __init__(self, qemu_path: str, kernel_path: str, machine: str = "netduino2"):
        self._qemu_path = qemu_path
        self._kernel_path = kernel_path
        self._machine = machine
        self._process = None

    def start(self, host: str, port: int) -> bool:
        """
        启动 QEMU 子进程 (作为 TCP 客户端连接)

        Returns:
            True 如果 QEMU 启动成功
        """
        cmd = [
            self._qemu_path,
            "-machine", self._machine,
            "-cpu", "cortex-m4",
            "-m", "size=32",
            "-global", "stm32f2xx-flash.sector-size=4096",
            "-display", "none",
            "-chardev", f"socket,id=ymodem0,host={host},port={port},server=off",
            "-serial", "chardev:ymodem0",
            "-kernel", self._kernel_path,
        ]

        print(f"[QEMU] Starting: {' '.join(cmd)}")
        try:
            self._process = subprocess.Popen(
                cmd,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
            )
            return True
        except FileNotFoundError:
            print(f"[QEMU] ERROR: qemu-system-arm not found at '{self._qemu_path}'")
            return False

    def stop(self):
        """终止 QEMU 进程"""
        if self._process:
            try:
                self._process.terminate()
                self._process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._process.kill()
                self._process.wait()
            self._process = None

    @property
    def running(self) -> bool:
        return self._process is not None and self._process.poll() is None


# ============================================================================
# TCP 服务器 (QEMU 连接到此服务器)
# ============================================================================

class QemuTcpServer:
    """
    TCP 服务器 — QEMU 连接到此服务器进行串口通信

    流程:
      1. 创建 server socket，绑定端口
      2. 在后台线程中等待 QEMU 连接
      3. 连接建立后，通过 get_connection() 获取 socket
    """

    def __init__(self, host: str = "127.0.0.1", port: int = 12345):
        self._host = host
        self._port = port
        self._server = None
        self._conn = None
        self._error = None

    def start(self) -> bool:
        """启动 TCP 服务器"""
        try:
            self._server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            self._server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            self._server.bind((self._host, self._port))
            self._server.listen(1)
            self._server.settimeout(30)  # 30 秒内等待 QEMU 连接
            print(f"[Server] Listening on {self._host}:{self._port}")
            return True
        except OSError as e:
            print(f"[Server] Failed to bind {self._host}:{self._port}: {e}")
            self._error = str(e)
            return False

    def accept(self, timeout: float = 30.0) -> Optional[socket.socket]:
        """
        等待 QEMU 连接 (阻塞)

        Returns:
            QEMU 的 socket 连接，超时返回 None
        """
        if self._server is None:
            return None

        try:
            self._server.settimeout(timeout)
            conn, addr = self._server.accept()
            print(f"[Server] QEMU connected from {addr}")
            self._conn = conn
            return conn
        except socket.timeout:
            print(f"[Server] Timeout waiting for QEMU connection ({timeout}s)")
            return None
        except OSError as e:
            print(f"[Server] Accept error: {e}")
            return None

    def close(self):
        """关闭服务器"""
        if self._server:
            self._server.close()
            self._server = None
        if self._conn:
            self._conn.close()
            self._conn = None


# ============================================================================
# 测试用例
# ============================================================================

class YmodemTester:
    """Ymodem 端到端测试编排"""

    def __init__(self, port: int, qemu_path: str, kernel_path: str):
        self._port = port
        self._qemu = QemuManager(qemu_path, kernel_path)
        self._server = QemuTcpServer("127.0.0.1", port)
        self._io = None
        self._shell = None
        self._results = []

    def run_all(self) -> bool:
        """运行所有测试用例 (包括 QEMU 生命周期管理)"""
        print("=" * 60)
        print("  MKRTOS Ymodem Network Integration Test")
        print("=" * 60)
        print(f"  Port      : {self._port}")
        print(f"  QEMU      : {self._qemu._qemu_path}")
        print(f"  Kernel    : {self._qemu._kernel_path}")
        print()

        # Step 1: 启动 TCP 服务器
        print("[Setup] Starting TCP server...")
        if not self._server.start():
            print("[FATAL] Cannot start TCP server")
            return False

        # Step 2: 启动 QEMU
        print("[Setup] Starting QEMU...")
        if not self._qemu.start("127.0.0.1", self._port):
            print("[FATAL] Cannot start QEMU")
            self._server.close()
            return False

        # Step 3: 等待 QEMU 连接
        print("[Setup] Waiting for QEMU to connect...")
        conn = self._server.accept(timeout=30.0)
        if conn is None:
            print("[FATAL] QEMU did not connect")
            self._qemu.stop()
            self._server.close()
            return False

        # Step 4: 初始化 I/O 和 Shell
        conn.settimeout(1.0)
        self._io = SocketYmodemIO(conn)
        self._shell = ShellInteraction(self._io)

        # Step 5: 等待 shell 启动完成
        print("[Setup] Waiting for kernel boot and shell prompt...")
        if not self._shell.wait_for_prompt(timeout=30.0):
            print("[FATAL] No shell prompt detected (kernel may have crashed)")
            self._cleanup()
            return False
        print("[Setup] Shell ready.")

        print()

        # Step 6: 运行测试
        try:
            self._test_send_small_file()
            self._test_send_large_file()
            self._test_roundtrip()
        finally:
            self._cleanup()

        # 汇总
        print()
        print("=" * 60)
        print("  Test Results Summary")
        print("=" * 60)
        passed = sum(1 for _, ok in self._results if ok)
        failed = sum(1 for _, ok in self._results if not ok)
        for name, ok in self._results:
            status = "PASS" if ok else "FAIL"
            print(f"  [{status}] {name}")
        print(f"\n  Total: {passed} passed, {failed} failed")
        print("=" * 60)

        return failed == 0

    def _cleanup(self):
        """清理资源"""
        if self._qemu.running:
            self._qemu.stop()
        self._server.close()

    def _record(self, name: str, ok: bool):
        self._results.append((name, ok))
        status = "\033[32mPASS\033[0m" if ok else "\033[31mFAIL\033[0m"
        print(f"  [{status}] {name}")

    # ---- 测试: 发送小文件 (128 字节, SOH 路径) ----
    def _test_send_small_file(self):
        name = "send_small_128B"
        print(f"--- {name} ---")
        filename = "ymodem_small.bin"
        test_data = bytes([i & 0xFF for i in range(128)])
        ok = self._do_send_test(filename, test_data)
        self._record(name, ok)

    # ---- 测试: 发送大文件 (~10KB, STX 1K 包路径) ----
    def _test_send_large_file(self):
        name = "send_large_10KB"
        print(f"--- {name} ---")
        filename = "ymodem_large.bin"
        test_data = bytearray()
        for i in range(10240):
            test_data.append((i * 7 + 13) & 0xFF)
        test_data = bytes(test_data)
        ok = self._do_send_test(filename, test_data)
        self._record(name, ok)

    # ---- 测试: 往返 (发送后接收回来比对) ----
    def _test_roundtrip(self):
        name = "roundtrip"
        print(f"--- {name} ---")
        filename = "ymodem_roundtrip.bin"
        test_data = b"".join(
            f"Line {i:04d}: MKRTOS Ymodem roundtrip test data.\n".encode()
            for i in range(50)
        )

        print(f"  [roundtrip] Step 1: sending {len(test_data)} bytes...")
        if not self._do_send_test(filename, test_data):
            self._record(name, False)
            return

        print(f"  [roundtrip] Step 2: requesting device to send back...")
        received = self._do_receive_test(f"/{filename}")

        if received is None:
            print(f"  [roundtrip] Failed to receive file back")
            self._record(name, False)
            return

        if received == test_data:
            print(f"  [roundtrip] Data match: {len(received)} bytes identical")
            self._record(name, True)
        else:
            print(f"  [roundtrip] Data MISMATCH: sent={len(test_data)}, received={len(received)}")
            for i in range(min(len(test_data), len(received))):
                if test_data[i] != received[i]:
                    print(f"  [roundtrip] First diff at byte {i}: "
                          f"expected 0x{test_data[i]:02X}, got 0x{received[i]:02X}")
                    break
            self._record(name, False)

    # ================================================================
    # 底层测试操作
    # ================================================================

    def _do_send_test(self, filename: str, data: bytes) -> bool:
        """发送文件到设备 (设备执行 ymodem rx)"""
        cmd = f"ymodem rx {filename}"
        if not self._shell.send_command(cmd):
            print("  [send] Failed to send command")
            return False

        # 直接进入 ymodem 模式 (send_command 已消费回显)
        sender = YmodemSender(self._io)
        sender.set_timeout(8.0)

        print(f"  [send] Sending {len(data)} bytes as '{filename}'...")
        ok = sender.send(filename, data)

        if not ok:
            print("  [send] Protocol transfer failed")
            return False

        # 等待结果消息
        output = self._shell.expect(b"Ymodem receive:", timeout=5.0)
        if output is None:
            print("  [send] No result message received")
            return False

        if b"SUCCESS" in output:
            print(f"  [send] Device confirmed: SUCCESS")
        else:
            print(f"  [send] Device reported FAILED")
            return False

        self._shell.wait_for_prompt(timeout=2.0)
        return True

    def _do_receive_test(self, remote_path: str) -> Optional[bytes]:
        """从设备接收文件 (设备执行 ymodem tx)"""
        cmd = f"ymodem tx {remote_path}"
        if not self._shell.send_command(cmd):
            print("  [recv] Failed to send command")
            return None

        receiver = YmodemReceiver(self._io)
        receiver.set_timeout(8.0)

        print(f"  [recv] Receiving file from '{remote_path}'...")
        filename, data = receiver.receive()

        if data is None:
            print("  [recv] Protocol receive failed")
            return None

        print(f"  [recv] Received '{filename}', {len(data)} bytes")

        # 等待结果消息
        output = self._shell.expect(b"Ymodem send:", timeout=5.0)
        if output is None:
            print("  [recv] No result message (may be OK if protocol completed)")

        self._shell.wait_for_prompt(timeout=2.0)
        return data


# ============================================================================
# 主入口
# ============================================================================

def main():
    parser = argparse.ArgumentParser(
        description="MKRTOS Ymodem Network Integration Test")
    parser.add_argument("--port", type=int, default=12345,
                        help="TCP port (default: 12345)")
    parser.add_argument("--qemu-path", default="qemu-system-arm",
                        help="Path to qemu-system-arm (default: qemu-system-arm)")
    parser.add_argument("--kernel", default=None,
                        help="Path to kernel.img (auto-detect)")
    args = parser.parse_args()

    # 自动检测 kernel 路径
    kernel_path = args.kernel
    if kernel_path is None:
        # 尝试相对于脚本位置的路径
        script_dir = os.path.dirname(os.path.abspath(__file__))
        project_dir = os.path.abspath(os.path.join(script_dir, "..", ".."))
        candidates = [
            os.path.join(project_dir, "mkrtos_img", "out", "kernel.img"),
            os.path.join(project_dir, "build", "deploy", "kernel.img"),
            os.path.join(os.getcwd(), "mkrtos_img", "out", "kernel.img"),
        ]
        for c in candidates:
            if os.path.isfile(c):
                kernel_path = c
                break

    if kernel_path is None or not os.path.isfile(kernel_path):
        print(f"[FATAL] kernel.img not found. Specify with --kernel")
        print(f"  Tried: {candidates}")
        sys.exit(1)

    print(f"[INFO] Using kernel: {kernel_path}")

    tester = YmodemTester(args.port, args.qemu_path, kernel_path)
    ok = tester.run_all()
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
