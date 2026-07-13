#!/bin/bash
# =============================================================================
# CCM4211 在线调试脚本 — pyOCD GDB Server + arm-none-eabi-gdb
#
# 用法:
#   bash mkrtos_script/debug_ccm4211.sh              # 启动 GDB Server，阻塞等待
#   bash mkrtos_script/debug_ccm4211.sh --gdb         # 启动 GDB Server + 自动连接 GDB
#   bash mkrtos_script/debug_ccm4211.sh --server-only # 仅启动 GDB Server (后台)
#   bash mkrtos_script/debug_ccm4211.sh --kill        # 停止 GDB Server
#
# 前置条件:
#   1. pyOCD 已安装
#   2. DAPLink/CMSIS-DAP 已连接
#   3. 固件已编译 (build/output/mkrtos.elf)
# =============================================================================
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---- 配置 ---------------------------------------------------------------
TARGET="cortex_m"
FREQ=200000
GDB_PORT="${GDB_PORT:-3333}"
TELNET_PORT="${TELNET_PORT:-4444}"
DEBUG_SCRIPT="${SCRIPT_DIR}/ccm4211/ccm4211_debug.py"
ELF="${PROJECT_DIR}/build/output/boot_sel.elf"

# GDB 路径
GDB="${TOOLCHAIN}/arm-none-eabi-gdb"
if [ ! -f "$GDB" ]; then
    GDB=$(which arm-none-eabi-gdb 2>/dev/null || echo "")
fi
if [ -z "$GDB" ]; then
    GDB="/home/zhangzheng/toolchains/gcc-arm-10.3-2021.07-x86_64-arm-none-eabi/bin/arm-none-eabi-gdb"
fi

# ---- 帮助信息 ---------------------------------------------------------------
show_help() {
    cat <<EOF
CCM4211 在线调试工具 (pyOCD + DAPLink)
========================================

用法: $0 [选项]

选项:
  (默认)        启动 GDB Server (前台阻塞), 终端 2 用 GDB 连接
  --gdb         启动 GDB Server + 自动连接 GDB (一键调试)
  --server-only 仅后台启动 GDB Server, 打印连接信息
  --kill        停止后台 GDB Server
  -h, --help    查看帮助

环境变量:
  GDB_PORT       GDB Server 端口 (默认 3333)
  TELNET_PORT    Telnet 端口 (默认 4444)

示例:
  # 终端 1: 启动 Server
  $0

  # 终端 2: 连接 GDB
  arm-none-eabi-gdb -ex 'target remote :3333' build/output/mkrtos.elf

  # 一键调试
  $0 --gdb

  # 停止
  $0 --kill
EOF
    exit 0
}

# ---- 参数解析 ---------------------------------------------------------------
MODE="server"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --gdb)          MODE="gdb"; shift ;;
        --server-only)  MODE="server-only"; shift ;;
        --kill)         MODE="kill"; shift ;;
        -h|--help)      show_help ;;
        *)              echo "未知参数: $1"; show_help ;;
    esac
done

# ---- 停止旧 Server ----------------------------------------------------------
kill_server() {
    pkill -f "pyocd gdbserver.*$GDB_PORT" 2>/dev/null || true
    sleep 0.5
}

if [[ "$MODE" == "kill" ]]; then
    echo "==> 停止 GDB Server..."
    kill_server
    echo "Done."
    exit 0
fi

# ---- 检查文件 ---------------------------------------------------------------
if [ ! -f "$DEBUG_SCRIPT" ]; then
    echo "ERROR: 找不到 $DEBUG_SCRIPT"
    exit 1
fi
if [ ! -f "$ELF" ]; then
    echo "WARNING: $ELF 不存在，调试时将无法加载符号"
fi

# ---- 启动 Server ------------------------------------------------------------
PYOCD_CMD="pyocd gdbserver \
    --target ${TARGET} \
    -M attach \
    -f ${FREQ} \
    --script ${DEBUG_SCRIPT} \
    --port ${GDB_PORT} \
    --telnet-port ${TELNET_PORT}"

echo "============================================"
echo "  CCM4211 Debug Server"
echo "============================================"
echo "  Target:    ${TARGET}"
echo "  SWD Freq:  ${FREQ} Hz"
echo "  GDB:       :${GDB_PORT}"
echo "  Telnet:    :${TELNET_PORT}"
echo "  Script:    ${DEBUG_SCRIPT}"
echo ""

if [[ "$MODE" == "server-only" ]]; then
    echo "==> 后台启动 GDB Server..."
    kill_server
    nohup ${PYOCD_CMD} > /tmp/ccm4211_gdbserver.log 2>&1 &
    sleep 2
    echo ""
    echo "GDB Server 已启动 (PID: $!)"
    echo "日志: /tmp/ccm4211_gdbserver.log"
    echo ""
    echo "连接 GDB:"
    echo "  ${GDB} -ex 'target remote :${GDB_PORT}' ${ELF}"
    echo ""
    echo "停止:"
    echo "  bash $0 --kill"
    exit 0
fi

if [[ "$MODE" == "gdb" ]]; then
    echo "==> 启动 GDB Server (后台)..."
    kill_server
    nohup ${PYOCD_CMD} > /tmp/ccm4211_gdbserver.log 2>&1 &
    PYOCD_PID=$!
    sleep 3

    # 检查 Server 是否启动成功
    if ! kill -0 $PYOCD_PID 2>/dev/null; then
        echo "ERROR: GDB Server 启动失败"
        cat /tmp/ccm4211_gdbserver.log
        exit 1
    fi

    echo "==> 启动 GDB..."
    ${GDB} -x "${SCRIPT_DIR}/ccm4211/.gdbinit" \
           -ex "target remote :${GDB_PORT}" \
           -ex "echo --- 已连接, 输入 ccm-restart 软复位 ---\n" \
           "$ELF"

    # GDB 退出后清理
    echo ""
    echo "==> 停止 GDB Server..."
    kill_server
    exit 0
fi

# ---- 前台 Server (默认) -----------------------------------------------------
echo "==> 启动 GDB Server (前台)..."
echo "    按 Ctrl+C 停止"
echo ""
echo "  在另一个终端连接 GDB (连接后务必复位):"
echo "    ${GDB} -ex 'target remote :${GDB_PORT}' -ex 'monitor reset halt' ${ELF}"
echo ""
trap 'kill_server' EXIT
exec ${PYOCD_CMD}
