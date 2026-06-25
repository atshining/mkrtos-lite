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

# 从生成的 partition_vars.sh 读取分区配置
PARTITION_VARS="$PROJECT_DIR/build/generated/partition_vars.sh"

if [ ! -f "$PARTITION_VARS" ]; then
    echo "Error: $PARTITION_VARS not found!"
    echo "Please run cmake configure first."
    exit 1
fi

source "$PARTITION_VARS"

echo "CONFIG_BOOTSTRAP_TEXT_SIZE = $BOOTSTRAP_TEXT_SIZE bytes"
echo "CONFIG_KNL_TEXT_SIZE      = $KNL_TEXT_SIZE bytes"
echo "CONFIG_APPFS_TEXT_SIZE    = $APPFS_TEXT_SIZE bytes"

# Flash 逻辑块大小
BLOCK_SIZE=${BLOCK_SIZE:-4096}
APPFS_BLOCKS=$((APPFS_TEXT_SIZE / BLOCK_SIZE))

# 输入文件
BOOT_SEL_BIN="$BIN_DIR/boot_sel.bin"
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

# 从分区表计算偏移和总大小
# 新布局: boot_sel(4KB) + boot_a(12KB) + boot_b(12KB) + cfg_a(4KB) + cfg_b(4KB) + kernel + appfs
BOOT_SEL_SIZE=$((BOOT_SEL_BLOCK_COUNT * BLOCK_SIZE))
BOOT_A_SIZE=$((BOOT_A_BLOCK_COUNT * BLOCK_SIZE))
BOOT_B_SIZE=$((BOOT_B_BLOCK_COUNT * BLOCK_SIZE))
CFG_A_SIZE=$((CFG_A_BLOCK_COUNT * BLOCK_SIZE))
CFG_B_SIZE=$((CFG_B_BLOCK_COUNT * BLOCK_SIZE))

KNL_OFFSET=${KERNEL_BYTE_OFFSET}
APPFS_OFFSET=$((APPFS_START_BLOCK * BLOCK_SIZE))
TOTAL_SIZE=$((APPFS_OFFSET + APPFS_TEXT_SIZE))

echo "  boot_sel offset:   0 (0x0)"
echo "  boot_a offset:     $BOOT_A_START_BLOCK * BLOCK_SIZE (0x$(printf '%X' $((BOOT_A_START_BLOCK * BLOCK_SIZE))))"
echo "  kernel offset:     $KNL_OFFSET (0x$(printf '%X' $KNL_OFFSET))"
echo "  appfs offset:      $APPFS_OFFSET (0x$(printf '%X' $APPFS_OFFSET))"
echo "  total image size:  $TOTAL_SIZE bytes (0x$(printf '%X' $TOTAL_SIZE))"

# 检查 boot_sel.bin
if [ ! -f "$BOOT_SEL_BIN" ]; then
    echo "Error: $BOOT_SEL_BIN not found!"
    exit 1
fi

# 创建全零填充的空白镜像
dd if=/dev/zero of="$OUTPUT_BIN" bs=1 count="$TOTAL_SIZE" 2>/dev/null

# 写入 boot_sel.bin 到偏移 0 (0x08000000, 4KB)
dd if="$BOOT_SEL_BIN" of="$OUTPUT_BIN" bs=1 seek=0 conv=notrunc 2>/dev/null

# 写入 bootstrap.bin 到 boot_a 偏移 (0x08001000, 12KB)
BOOT_A_OFFSET=$((BOOT_A_START_BLOCK * BLOCK_SIZE))
dd if="$BOOT_BIN" of="$OUTPUT_BIN" bs=1 seek="$BOOT_A_OFFSET" conv=notrunc 2>/dev/null

# 写入 bootstrap.bin 到 boot_b 偏移 (0x08004000, 12KB) — 相同代码，不同链接地址
# 注意: boot_a 和 boot_b 共享同一链接地址 (0x08001000), 实际生产需要分别链接
BOOT_B_OFFSET=$((BOOT_B_START_BLOCK * BLOCK_SIZE))
dd if="$BOOT_BIN" of="$OUTPUT_BIN" bs=1 seek="$BOOT_B_OFFSET" conv=notrunc 2>/dev/null

# 写入 knl.bin 到内核偏移
dd if="$KNL_BIN" of="$OUTPUT_BIN" bs=1 seek="$KNL_OFFSET" conv=notrunc 2>/dev/null

# 写入 appfs.img
dd if="$APPFS_IMG" of="$OUTPUT_BIN" bs=1 seek="$APPFS_OFFSET" conv=notrunc 2>/dev/null

echo "============================================"
echo "Done! Image created: $OUTPUT_BIN"
echo "  $(stat -c%s "$OUTPUT_BIN") bytes"
echo ""
echo "  Layout:"
echo "    [0x00000 - 0x$(printf '%05X' $((BOOT_SEL_SIZE - 1)))] boot_sel.bin"
echo "    [0x$(printf '%05X' $BOOT_A_OFFSET) - 0x$(printf '%05X' $((BOOT_B_OFFSET - 1)))] bootstrap.bin (boot_a)"
echo "    [0x$(printf '%05X' $BOOT_B_OFFSET) - 0x$(printf '%05X' $((BOOT_B_OFFSET + BOOT_B_SIZE - 1)))] bootstrap.bin (boot_b)"
echo "    [0x$(printf '%05X' $KNL_OFFSET) - 0x$(printf '%05X' $((APPFS_OFFSET - 1)))] mkrtos.bin"
echo "    [0x$(printf '%05X' $APPFS_OFFSET) - 0x$(printf '%05X' $((TOTAL_SIZE - 1)))] appfs.img"
echo "============================================"
