#!/bin/bash
# =============================================================================
# QEMU 网络测试启动脚本 — 串口通过 TCP 连接到远端
#
# QEMU 作为 TCP 客户端连接到你预先启动的 TCP 服务器。
# UART0 的输出通过此 TCP 连接发送，输入也从此 TCP 连接读取。
#
# 与 run_m3.sh 的区别:
#   - -display none     : 无头模式 (不需要 SDL 窗口)
#   - -chardev socket   : UART0 通过 TCP socket 暴露
#
# 用法:
#   # 先启动 TCP 服务器:
#   python3 -c "
#   import socket
#   s = socket.socket()
#   s.bind(('127.0.0.1', 12345))
#   s.listen(1)
#   conn, addr = s.accept()
#   print(f'QEMU connected from {addr}')
#   # ... 读写 conn ...
#   "
#
#   # 然后启动 QEMU:
#   ./run_m3_network.sh 12345
#
# 或直接使用测试脚本:
#   ./test_ymodem_net.sh --build
# =============================================================================

PORT=${1:-12345}
HOST=${2:-127.0.0.1}
MACHINE=${3:-netduino2}

PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"

echo "=============================================="
echo "  MKRTOS Ymodem Network Test - QEMU Launcher"
echo "=============================================="
echo "  Machine  : ${MACHINE}"
echo "  TCP Peer : ${HOST}:${PORT}"
echo "  Note     : QEMU will connect TO this address"
echo "=============================================="
echo ""

qemu-system-arm \
    -machine ${MACHINE} \
    -cpu cortex-m4 \
    -m size=32 \
    -global stm32f2xx-flash.sector-size=4096 \
    -display none \
    -chardev socket,id=ymodem0,host=${HOST},port=${PORT},server=off \
    -serial chardev:ymodem0 \
    -kernel "${PROJECT_DIR}/mkrtos_img/out/kernel.img"
