#!/bin/bash
# =============================================================================
# MKRTOS GDB 调试启动脚本 — netduino2 + 网络
#
# 用法:
#   ./debug_m3.sh 1234              # GDB on tcp:1234 (默认)
#   ./debug_m3.sh 1234 --headless   # 无头模式
# =============================================================================

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

GDB_PORT="${1:-1234}"
HEADLESS=false
KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"

[[ "$2" = "--headless" || "$3" = "--headless" ]] && HEADLESS=true

if [ ! -f "$KERNEL" ]; then
    KERNEL="${PROJECT_DIR}/mkrtos_img/out/kernel.img"
fi
if [ ! -f "$KERNEL" ]; then
    echo "ERROR: kernel not found."
    exit 1
fi

echo "=========================================="
echo "  MKRTOS GDB Debug — port ${GDB_PORT}"
echo "=========================================="
echo "  Kernel: ${KERNEL}"
echo ""
echo "  Connect with:"
echo "    arm-none-eabi-gdb -ex 'target remote :${GDB_PORT}' build/output/mkrtos.elf"
echo ""

QEMU_ARGS=(
    -machine netduino2 -cpu cortex-m4
    -m size=2
    -global stm32f2xx-flash.sector-size=4096
    -nic user,model=stellaris_enet
    -serial stdio
    -S -gdb "tcp::${GDB_PORT}"
    -kernel "${KERNEL}"
)

if [ "$HEADLESS" = true ]; then
    QEMU_ARGS+=(-display none)
else
    QEMU_ARGS+=(-display sdl -serial pty)
fi

exec qemu-system-arm "${QEMU_ARGS[@]}"
