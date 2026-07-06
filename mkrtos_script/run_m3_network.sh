#!/bin/bash
# =============================================================================
# MKRTOS QEMU 网络测试启动脚本 — 无头模式 + 网络 + 串口输出
#
# 用法:
#   ./run_m3_network.sh                    # 默认端口, user 模式网络
#   ./run_m3_network.sh --port 12346       # 指定 TCP 端口 (远程测试用)
#   ./run_m3_network.sh --tap tap0         # tap 模式 (需要 root)
#   ./run_m3_network.sh --dump net.pcap    # 抓包分析
# =============================================================================

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---- 默认参数 ----
PORT=""
TAP_IF=""
PCAP_FILE=""
KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"
MACHINE="netduino2"
CPU="cortex-m4"

# ---- 解析参数 ----
while [[ $# -gt 0 ]]; do
    case "$1" in
        --port)  PORT="$2"; shift 2 ;;
        --tap)   TAP_IF="$2"; shift 2 ;;
        --dump)  PCAP_FILE="$2"; shift 2 ;;
        --kernel) KERNEL="$2"; shift 2 ;;
        *)       shift ;;
    esac
done

# ---- 查找 kernel ----
if [ ! -f "$KERNEL" ]; then
    KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"
fi
if [ ! -f "$KERNEL" ]; then
    echo "ERROR: kernel not found. Build first:"
    echo "  cd $(dirname "$0") && ./build_netduino2.sh"
    exit 1
fi

echo "=========================================="
echo "  MKRTOS Network Test — QEMU Launcher"
echo "=========================================="
echo "  Kernel : ${KERNEL} ($(stat -c%s "$KERNEL" 2>/dev/null || echo '?') bytes)"
echo "  Machine: ${MACHINE}"
echo ""

# ---- 构建网络参数 ----
NET_ARGS=()
if [ -n "$TAP_IF" ]; then
    echo "  Net    : tap,ifname=${TAP_IF}"
    NET_ARGS=(-nic tap,model=stellaris_enet,ifname="${TAP_IF}",script=no,downscript=no)
elif [ -n "$PORT" ]; then
    echo "  Net    : socket,connect=127.0.0.1:${PORT}"
    NET_ARGS=(-nic socket,model=stellaris_enet,connect="127.0.0.1:${PORT}")
else
    echo "  Net    : user (NAT, DHCP)"
    NET_ARGS=(-nic user,model=stellaris_enet)
fi

# ---- PCAP 抓包 ----
PCAP_ARGS=()
if [ -n "$PCAP_FILE" ]; then
    echo "  Pcap   : ${PCAP_FILE}"
    PCAP_ARGS=(-object filter-dump,id=dump,netdev=hub0port0,file="${PCAP_FILE}")
fi

echo "  Serial : stdio"
echo "  Mode   : headless"
echo ""
echo "  ╔══════════════════════════════════════╗"
echo "  ║  DHCP will assign 10.0.2.15         ║"
echo "  ║  Type 'test' in shell to run tests  ║"
echo "  ╚══════════════════════════════════════╝"
echo ""

exec qemu-system-arm \
    -machine "${MACHINE}" \
    -cpu "${CPU}" \
    -m size=32 \
    -global stm32f2xx-flash.sector-size=4096 \
    -display none \
    -serial stdio \
    "${NET_ARGS[@]}" \
    "${PCAP_ARGS[@]}" \
    -kernel "${KERNEL}"
