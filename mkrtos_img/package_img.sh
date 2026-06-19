#!/bin/bash
#
# package_img.sh - 打包 boot、knl 和 appfs 为单一镜像
#
# 打包顺序: boot + knl + appfs
# - boot 偏移为 0
# - knl 偏移由 CONFIG_BOOTSTRAP_TEXT_SIZE 决定
# - appfs 偏移由 CONFIG_BOOTSTRAP_TEXT_SIZE + CONFIG_KNL_TEXT_SIZE 决定
#
# 使用方式:
#   在完成 cmake build && ninja install 后执行
#   ./mkrtos_img/package_img.sh

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BIN_DIR="$SCRIPT_DIR/bin"
OUT_DIR="$SCRIPT_DIR/out"
APP_DIR="$SCRIPT_DIR/app"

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

# 读取 CONFIG_KNL_TEXT_SIZE
KNL_TEXT_SIZE_HEX=$(grep -E "^#define CONFIG_KNL_TEXT_SIZE " "$AUTOCONF_H" | awk '{print $3}')
if [ -z "$KNL_TEXT_SIZE_HEX" ]; then
    echo "Error: Cannot read CONFIG_KNL_TEXT_SIZE from $AUTOCONF_H"
    exit 1
fi

# 读取 CONFIG_APPFS_TEXT_SIZE
APPFS_TEXT_SIZE_HEX=$(grep -E "^#define CONFIG_APPFS_TEXT_SIZE " "$AUTOCONF_H" | awk '{print $3}')
if [ -z "$APPFS_TEXT_SIZE_HEX" ]; then
    echo "Error: Cannot read CONFIG_APPFS_TEXT_SIZE from $AUTOCONF_H"
    exit 1
fi

# 转换为十进制
BOOTSTRAP_TEXT_SIZE=$((BOOTSTRAP_TEXT_SIZE_HEX))
KNL_TEXT_SIZE=$((KNL_TEXT_SIZE_HEX))
APPFS_TEXT_SIZE=$((APPFS_TEXT_SIZE_HEX))

echo "CONFIG_BOOTSTRAP_TEXT_SIZE = $BOOTSTRAP_TEXT_SIZE_HEX ($BOOTSTRAP_TEXT_SIZE bytes)"
echo "CONFIG_KNL_TEXT_SIZE      = $KNL_TEXT_SIZE_HEX ($KNL_TEXT_SIZE bytes)"
echo "CONFIG_APPFS_TEXT_SIZE    = $APPFS_TEXT_SIZE_HEX ($APPFS_TEXT_SIZE bytes)"

# Flash 逻辑块大小 (16KB)
BLOCK_SIZE=16384
APPFS_BLOCKS=$((APPFS_TEXT_SIZE / BLOCK_SIZE))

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

# 定位 appfs_pack 工具
APPFS_PACK="$PROJECT_DIR/build/tools/bin/appfs_pack"
if [ ! -x "$APPFS_PACK" ]; then
    echo "Error: appfs_pack not found at $APPFS_PACK"
    echo "Please ensure the build completed successfully (host_tools target)."
    exit 1
fi

# 创建输出目录
mkdir -p "$OUT_DIR"

# 输出文件
OUTPUT_BIN="$OUT_DIR/kernel.img"
APPFS_IMG="$OUT_DIR/appfs.img"

echo "============================================"
echo "Packaging boot, kernel and appfs image..."
echo "  boot:  $BOOT_BIN"
echo "  knl:   $KNL_BIN"
echo "  app:   $APP_DIR"
echo "  out:   $OUTPUT_BIN"
echo "============================================"

# 获取各文件大小
BOOT_SIZE=$(stat -c%s "$BOOT_BIN" 2>/dev/null)
KNL_SIZE=$(stat -c%s "$KNL_BIN" 2>/dev/null)

echo "  bootstrap.bin size: $BOOT_SIZE bytes"
echo "  mkrtos.bin size:    $KNL_SIZE bytes"

# =====================================================
# 步骤 1: 使用 appfs_pack 打包 app 目录
# =====================================================
# 确保 app 目录存在（为空时生成有效的空 AppFS 文件系统镜像）
mkdir -p "$APP_DIR"

echo ""
echo "--- Step 1: Packing app directory into AppFS image ---"
echo "  Input:  $APP_DIR"
echo "  Output: $APPFS_IMG"
echo "  Block size: $BLOCK_SIZE"
echo "  Block count: $APPFS_BLOCKS"

$APPFS_PACK -i "$APP_DIR" -o "$APPFS_IMG" -b "$BLOCK_SIZE" -n "$APPFS_BLOCKS" -f

APPFS_IMG_SIZE=$(stat -c%s "$APPFS_IMG" 2>/dev/null)
echo "  appfs.img size: $APPFS_IMG_SIZE bytes"

if [ "$APPFS_IMG_SIZE" -ne "$APPFS_TEXT_SIZE" ]; then
    echo "Error: appfs.img size ($APPFS_IMG_SIZE) != APPFS_TEXT_SIZE ($APPFS_TEXT_SIZE)"
    echo "The app directory contents may exceed the reserved partition size."
    exit 1
fi

# =====================================================
# 步骤 2: 组装最终镜像
# =====================================================
echo ""
echo "--- Step 2: Assembling kernel.img ---"

# 计算偏移和总大小
KNL_OFFSET=$BOOTSTRAP_TEXT_SIZE
APPFS_OFFSET=$((BOOTSTRAP_TEXT_SIZE + KNL_TEXT_SIZE))
TOTAL_SIZE=$((BOOTSTRAP_TEXT_SIZE + KNL_TEXT_SIZE + APPFS_TEXT_SIZE))

echo "  kernel offset:    $KNL_OFFSET (0x$(printf '%X' $KNL_OFFSET))"
echo "  appfs offset:     $APPFS_OFFSET (0x$(printf '%X' $APPFS_OFFSET))"
echo "  total image size: $TOTAL_SIZE bytes (0x$(printf '%X' $TOTAL_SIZE))"

# 创建全零填充的空白镜像
dd if=/dev/zero of="$OUTPUT_BIN" bs=1 count="$TOTAL_SIZE" 2>/dev/null

# 写入 boot.bin 到偏移 0
dd if="$BOOT_BIN" of="$OUTPUT_BIN" bs=1 seek=0 conv=notrunc 2>/dev/null

# 写入 knl.bin 到偏移 BOOTSTRAP_TEXT_SIZE
dd if="$KNL_BIN" of="$OUTPUT_BIN" bs=1 seek="$KNL_OFFSET" conv=notrunc 2>/dev/null

# 写入 appfs.img 到偏移 BOOTSTRAP_TEXT_SIZE + KNL_TEXT_SIZE
dd if="$APPFS_IMG" of="$OUTPUT_BIN" bs=1 seek="$APPFS_OFFSET" conv=notrunc 2>/dev/null

echo "============================================"
echo "Done! Image created: $OUTPUT_BIN"
echo "  $(stat -c%s "$OUTPUT_BIN") bytes"
echo ""
echo "  Layout:"
echo "    [0x00000 - 0x$(printf '%05X' $((BOOTSTRAP_TEXT_SIZE - 1)))] bootstrap.bin"
echo "    [0x$(printf '%05X' $KNL_OFFSET) - 0x$(printf '%05X' $((APPFS_OFFSET - 1)))] mkrtos.bin (+ padding)"
echo "    [0x$(printf '%05X' $APPFS_OFFSET) - 0x$(printf '%05X' $((TOTAL_SIZE - 1)))] appfs.img"
echo "============================================"
