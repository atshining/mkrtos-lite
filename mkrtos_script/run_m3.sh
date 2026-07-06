#!/bin/bash
# =============================================================================
# MKRTOS QEMU netduino2 启动脚本 (带网络)
#
# 用法:
#   ./run_m3.sh                    # GUI 模式 + 网络, 默认 kernel
#   ./run_m3.sh --headless        # 无头模式 (serial only)
#   ./run_m3.sh --debug 1234      # GDB 调试
#   ./run_m3.sh --kernel /path    # 指定 kernel 路径
# =============================================================================

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

MACHINE="netduino2"
CPU="cortex-m4"
HEADLESS=false
GDB_PORT=""
# 优先使用打包好的 kernel.img (含 bootloader + 向量表)，其次原始二进制
KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"
KERNEL_RAW="${PROJECT_DIR}/build/output/mkrtos"

# ---- 解析参数 ----
while [[ $# -gt 0 ]]; do
    case "$1" in
        --headless) HEADLESS=true; shift ;;
        --debug)    GDB_PORT="$2"; shift 2 ;;
        --kernel)   KERNEL="$2"; KERNEL_RAW="$2"; shift 2 ;;
        *)          echo "Unknown: $1"; shift ;;
    esac
done

# ---- kernel 查找 ----
if [ ! -f "$KERNEL" ]; then
    KERNEL="$KERNEL_RAW"
fi
if [ ! -f "$KERNEL" ]; then
    echo "ERROR: kernel not found at ${KERNEL}"
    echo "  Run build_netduino2.sh first."
    exit 1
fi

echo "=========================================="
echo "  MKRTOS netduino2 QEMU"
echo "=========================================="
echo "  Kernel : ${KERNEL}"
echo "  Size   : $(stat -c%s "$KERNEL" 2>/dev/null || echo '?') bytes"
echo "  Network: stellaris_enet (user mode)"
echo ""

# ---- QEMU 参数 ----
QEMU_ARGS=(
    -machine "${MACHINE}" -cpu "${CPU}"
    -m size=32
    -global stm32f2xx-flash.sector-size=4096
    -nic user,model=stellaris_enet
    -kernel "${KERNEL}"
)

if [ "$HEADLESS" = true ]; then
    QEMU_ARGS+=(-display none -serial stdio)
    echo "  Mode   : headless (no GUI)"
else
    QEMU_ARGS+=(-display sdl -serial stdio -serial pty)
    echo "  Mode   : GUI (SDL)"
fi

if [ -n "$GDB_PORT" ]; then
    QEMU_ARGS+=(-S -gdb tcp::${GDB_PORT})
    echo "  GDB    : tcp::${GDB_PORT}"
fi

echo ""

exec qemu-system-arm "${QEMU_ARGS[@]}"
