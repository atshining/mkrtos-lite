#!/bin/bash
#
# package_img.sh - 打包 boot 和 knl 的 bin 文件为单一镜像
#
# 打包顺序: boot + knl
# - boot 偏移为 0
# - knl 偏移由 CONFIG_BOOTSTRAP_TEXT_SIZE 决定
#
# 使用方式:
#   在完成 cmake build && ninja install 后执行
#   ./mkrtos_img/package_img.sh

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BIN_DIR="$SCRIPT_DIR/bin"
OUT_DIR="$SCRIPT_DIR/out"

# 从 build/autoconf.h 读取配置
AUTOCONF_H="$PROJECT_DIR/build/autoconf.h"

if [ ! -f "$AUTOCONF_H" ]; then
    echo "Error: $AUTOCONF_H not found!"
    echo "Please run cmake configure and ninja build first."
    exit 1
fi

# 读取 CONFIG_BOOTSTRAP_TEXT_SIZE (十六进制格式如 0x2000)
BOOTSTRAP_TEXT_SIZE_HEX=$(grep -E "^#define CONFIG_BOOTSTRAP_TEXT_SIZE " "$AUTOCONF_H" | awk '{print $3}')
if [ -z "$BOOTSTRAP_TEXT_SIZE_HEX" ]; then
    echo "Error: Cannot read CONFIG_BOOTSTRAP_TEXT_SIZE from $AUTOCONF_H"
    exit 1
fi

# 转换为十进制
BOOTSTRAP_TEXT_SIZE=$((BOOTSTRAP_TEXT_SIZE_HEX))
echo "CONFIG_BOOTSTRAP_TEXT_SIZE = $BOOTSTRAP_TEXT_SIZE_HEX ($BOOTSTRAP_TEXT_SIZE bytes)"

# 输入文件
BOOT_BIN="$BIN_DIR/bootstrap.bin"
KNL_BIN="$BIN_DIR/mkrtos.bin"

# 检查输入文件
if [ ! -f "$BOOT_BIN" ]; then
    echo "Error: $BOOT_BIN not found!"
    echo "Please run 'ninja install' in the build directory first."
    exit 1
fi

if [ ! -f "$KNL_BIN" ]; then
    echo "Error: $KNL_BIN not found!"
    echo "Please run 'ninja install' in the build directory first."
    exit 1
fi

# 创建输出目录
mkdir -p "$OUT_DIR"

# 输出文件
OUTPUT_BIN="$OUT_DIR/kernel.img"

echo "============================================"
echo "Packaging boot and kernel image..."
echo "  boot: $BOOT_BIN"
echo "  knl:  $KNL_BIN"
echo "  out:  $OUTPUT_BIN"
echo "============================================"

# 获取各文件大小
BOOT_SIZE=$(stat -c%s "$BOOT_BIN" 2>/dev/null)
KNL_SIZE=$(stat -c%s "$KNL_BIN" 2>/dev/null)

echo "  boot.bin size:  $BOOT_SIZE bytes"
echo "  mkrtos.bin size: $KNL_SIZE bytes"

# --- 打包过程 ---
# 1. 创建空文件，大小等于 BOOTSTRAP_TEXT_SIZE + knl.bin 大小
TOTAL_SIZE=$((BOOTSTRAP_TEXT_SIZE + KNL_SIZE))
echo "  total image size: $TOTAL_SIZE bytes"

# 用 dd 创建全零填充的空白镜像
dd if=/dev/zero of="$OUTPUT_BIN" bs=1 count="$TOTAL_SIZE" 2>/dev/null

# 2. 写入 boot.bin 到偏移 0
dd if="$BOOT_BIN" of="$OUTPUT_BIN" bs=1 seek=0 conv=notrunc 2>/dev/null

# 3. 写入 knl.bin 到偏移 BOOTSTRAP_TEXT_SIZE
dd if="$KNL_BIN" of="$OUTPUT_BIN" bs=1 seek="$BOOTSTRAP_TEXT_SIZE" conv=notrunc 2>/dev/null

echo "============================================"
echo "Done! Image created: $OUTPUT_BIN"
echo "  $(stat -c%s "$OUTPUT_BIN") bytes"
echo "============================================"
