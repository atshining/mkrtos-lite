#!/bin/bash
# =============================================================================
# MKRTOS 网络端到端测试 — 编译 + QEMU 运行 + 触发测试
#
# 用法:
#   ./run_net_test.sh                # 编译并运行网络测试
#   ./run_net_test.sh --no-build     # 跳过编译
#   ./run_net_test.sh --pcap dump.pcap  # 抓包
# =============================================================================

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

DO_BUILD=true
PCAP_FILE=""
TIMEOUT=30  # QEMU 运行秒数

while [[ $# -gt 0 ]]; do
    case "$1" in
        --no-build) DO_BUILD=false; shift ;;
        --pcap)     PCAP_FILE="$2"; shift 2 ;;
        --timeout)  TIMEOUT="$2"; shift 2 ;;
        *)          shift ;;
    esac
done

echo "=========================================="
echo "  MKRTOS Network Integration Test"
echo "=========================================="

# ---- Step 1: Build ----
if [ "$DO_BUILD" = true ]; then
    echo ""
    echo "[1/2] Building..."
    bash "$SCRIPT_DIR/build_netduino2.sh"
else
    echo ""
    echo "[1/2] Build SKIPPED (--no-build)"
fi

# ---- Step 2: Run QEMU ----
echo ""
echo "[2/2] Running QEMU (timeout=${TIMEOUT}s)..."
echo ""

KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"
if [ ! -f "$KERNEL" ]; then
    KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"
fi

QEMU_CMD=(qemu-system-arm
    -machine netduino2 -cpu cortex-m4
    -m size=32
    -global stm32f2xx-flash.sector-size=4096
    -display none
    -serial stdio
    -nic user,model=stellaris_enet
    -kernel "$KERNEL"
)

if [ -n "$PCAP_FILE" ]; then
    QEMU_CMD+=(-object "filter-dump,id=dump,netdev=hub0port0,file=${PCAP_FILE}")
    echo "  Pcap: ${PCAP_FILE}"
fi

# 将 QEMU 的 stderr 重定向到 stdout 合并输出
# 使用 timeout 在超时后杀掉 QEMU
exec timeout "$TIMEOUT" "${QEMU_CMD[@]}" 2>&1

echo ""
echo "=========================================="
echo "  Test complete (QEMU exited or timeout)"
echo "=========================================="
