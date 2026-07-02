#!/bin/bash
# =============================================================================
# Ymodem 网络端到端测试 — 一键编排脚本
#
# 流程:
#   1. 检查依赖 (python3, qemu-system-arm)
#   2. 编译内核 (可选, 默认跳过 — 传 --build 强制编译)
#   3. 运行 Python 测试套件 (Python 脚本自动启动/管理 QEMU)
#
# 用法:
#   ./test_ymodem_net.sh [--build] [--port PORT]
#   ./test_ymodem_net.sh --build --port 12345
# =============================================================================

set -e

# ---- 默认参数 ----
PORT=12345
DO_BUILD=false
QEMU_PATH="qemu-system-arm"

# ---- 解析参数 ----
while [[ $# -gt 0 ]]; do
    case "$1" in
        --build)
            DO_BUILD=true
            shift
            ;;
        --port)
            PORT="$2"
            shift 2
            ;;
        *)
            echo "Unknown option: $1"
            echo "Usage: $0 [--build] [--port PORT]"
            exit 1
            ;;
    esac
done

# ---- 路径 ----
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---- Step 1: 检查依赖 ----
echo "=============================================="
echo "  Ymodem Network Integration Test"
echo "=============================================="
echo "  Project : ${PROJECT_DIR}"
echo "  TCP Port: ${PORT}"
echo ""

echo "[Step 1/3] Checking dependencies..."

if ! command -v python3 &>/dev/null; then
    echo "[FATAL] python3 not found"
    exit 1
fi

if ! command -v "$QEMU_PATH" &>/dev/null; then
    echo "[FATAL] ${QEMU_PATH} not found"
    exit 1
fi

echo "  python3          : $(python3 --version)"
echo "  qemu-system-arm  : $($QEMU_PATH --version 2>&1 | head -1)"
echo "  OK"

# ---- Step 2: 编译内核 (可选) ----
echo ""
echo "[Step 2/3] Building kernel..."

if [ "$DO_BUILD" = true ]; then
    echo "  Building (this may take a while)..."
    cd "$PROJECT_DIR"
    bash "$SCRIPT_DIR/build_netduino2.sh"
    echo "  Build complete."
else
    KERNEL_IMG="$PROJECT_DIR/mkrtos_img/out/kernel.img"
    if [ -f "$KERNEL_IMG" ]; then
        echo "  Using existing kernel.img (pass --build to rebuild)"
        echo "  Image: $KERNEL_IMG ($(stat -c%s "$KERNEL_IMG") bytes)"
    else
        echo "  kernel.img not found, building..."
        cd "$PROJECT_DIR"
        bash "$SCRIPT_DIR/build_netduino2.sh"
    fi
fi

# ---- Step 3: 运行测试 ----
echo ""
echo "[Step 3/3] Running Ymodem tests..."
echo ""

PYTHON_TEST="$PROJECT_DIR/mkrtos_tool/ymodem_test/qemu_ymodem_test.py"
KERNEL_IMG="$PROJECT_DIR/mkrtos_img/out/kernel.img"
TEST_RESULT=0

python3 "$PYTHON_TEST" \
    --port "$PORT" \
    --qemu-path "$QEMU_PATH" \
    --kernel "$KERNEL_IMG" || TEST_RESULT=$?

# ---- 结果 ----
echo ""
if [ $TEST_RESULT -eq 0 ]; then
    echo "=============================================="
    echo "  ALL TESTS PASSED"
    echo "=============================================="
else
    echo "=============================================="
    echo "  SOME TESTS FAILED (exit code: $TEST_RESULT)"
    echo "=============================================="
fi

exit $TEST_RESULT
