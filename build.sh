#!/bin/bash
# =============================================================================
# MKRTOS 顶层编译脚本
#
# 用法:
#   ./build.sh [BOARD] [BUILD_TYPE]
#
# 参数:
#   BOARD      - 目标板卡名称 (默认: netduino2)
#   BUILD_TYPE - Debug 或 Release (默认: Debug)
#
# 示例:
#   ./build.sh                          # netduino2 Debug
#   ./build.sh netduino2                # netduino2 Debug
#   ./build.sh netduino2 Release        # netduino2 Release
#   ./build.sh -l                       # 列出所有可用板卡
# =============================================================================

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")/mkrtos_script" && pwd)"

# ---- 帮助 / 列表 ----
if [[ "$1" == "-h" || "$1" == "--help" ]]; then
    echo "Usage: $0 [BOARD] [BUILD_TYPE]"
    echo ""
    echo "参数:"
    echo "  BOARD      - 目标板卡名称 (默认: netduino2)"
    echo "  BUILD_TYPE - Debug 或 Release (默认: Debug)"
    echo ""
    echo "示例:"
    echo "  $0                          # netduino2 Debug"
    echo "  $0 netduino2                # netduino2 Debug"
    echo "  $0 netduino2 Release        # netduino2 Release"
    echo "  $0 -l                       # 列出可用板卡"
    echo ""
    echo "可用板卡:"
    for script in "$SCRIPT_DIR"/build_*.sh; do
        if [[ -f "$script" ]]; then
            board=$(basename "$script" | sed 's/^build_//; s/\.sh$//')
            echo "  - $board"
        fi
    done
    exit 0
fi

if [[ "$1" == "-l" || "$1" == "--list" ]]; then
    echo "可用板卡:"
    for script in "$SCRIPT_DIR"/build_*.sh; do
        if [[ -f "$script" ]]; then
            board=$(basename "$script" | sed 's/^build_//; s/\.sh$//')
            echo "  - $board"
        fi
    done
    exit 0
fi

# ---- 参数解析 ----
BOARD="${1:-netduino2}"
BUILD_TYPE="${2:-Debug}"

# ---- 查找板卡编译脚本 ----
BUILD_SCRIPT="${SCRIPT_DIR}/build_${BOARD}.sh"

if [[ ! -f "$BUILD_SCRIPT" ]]; then
    echo "错误: 未找到板卡 '${BOARD}' 的编译脚本"
    echo "  期望路径: ${BUILD_SCRIPT}"
    echo ""
    echo "可用板卡:"
    for script in "$SCRIPT_DIR"/build_*.sh; do
        if [[ -f "$script" ]]; then
            board=$(basename "$script" | sed 's/^build_//; s/\.sh$//')
            echo "  - $board"
        fi
    done
    exit 1
fi

# ---- 执行编译 ----
echo "============================================"
echo "  MKRTOS 编译"
echo "  Board: ${BOARD}"
echo "  Type:  ${BUILD_TYPE}"
echo "============================================"
echo ""

bash "$BUILD_SCRIPT" "$BUILD_TYPE"
