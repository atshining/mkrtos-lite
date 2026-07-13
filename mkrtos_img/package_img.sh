#!/bin/bash
# package_img.sh — 打包 boot、knl 和 appfs 为 kernel.img + appfs.img
# 用法: 完成 cmake build && ninja install 后执行

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BIN_DIR="$SCRIPT_DIR/bin"
OUT_DIR="$SCRIPT_DIR/out"
APP_DIR="$SCRIPT_DIR/app"

PARTITION_VARS="$PROJECT_DIR/build/generated/partition_vars.sh"
if [ ! -f "$PARTITION_VARS" ]; then
    echo "Error: $PARTITION_VARS not found! Run cmake configure first."
    exit 1
fi
source "$PARTITION_VARS"

BLOCK_SIZE=${BLOCK_SIZE:-4096}

# 输入文件
BOOT_SEL_BIN="$BIN_DIR/boot_sel.bin"
BOOT_BIN="$BIN_DIR/bootstrap.bin"
KNL_BIN="$BIN_DIR/mkrtos.bin"
APPFS_PACK="$PROJECT_DIR/build/tools/bin/appfs_pack"

# 检查依赖
for f in "$BOOT_BIN" "$KNL_BIN" "$BOOT_SEL_BIN"; do
    [ -f "$f" ] || { echo "Error: $f not found! Run 'ninja install' first."; exit 1; }
done
[ -x "$APPFS_PACK" ] || { echo "Error: appfs_pack not found at $APPFS_PACK"; exit 1; }

mkdir -p "$OUT_DIR" "$APP_DIR"

OUTPUT_BIN="$OUT_DIR/kernel.img"
APPFS_IMG="$OUT_DIR/appfs.img"

echo "============================================"
echo "Packaging: boot + kernel + appfs"
echo "  BOOTSTRAP_TEXT_SIZE = $BOOTSTRAP_TEXT_SIZE"
echo "  KNL_TEXT_SIZE       = $KNL_TEXT_SIZE"
echo "  APPFS_TEXT_SIZE     = $APPFS_TEXT_SIZE"
echo "============================================"

# ---- 步骤 1: 打包 appfs（自动尺寸，不填充空白尾块） ----
echo ""
echo "--- [1/2] Packing appfs (auto-sized) ---"
$APPFS_PACK -i "$APP_DIR" -o "$APPFS_IMG" -b "$BLOCK_SIZE" -f

APPFS_IMG_SIZE=$(stat -c%s "$APPFS_IMG" 2>/dev/null)
echo "  appfs.img: $APPFS_IMG_SIZE bytes"

if [ "$APPFS_IMG_SIZE" -gt "$APPFS_TEXT_SIZE" ]; then
    echo "Error: appfs.img ($APPFS_IMG_SIZE) exceeds partition size ($APPFS_TEXT_SIZE)"
    exit 1
fi

# ---- 步骤 2: 组装 kernel.img（0xFF 填充空白） ----
echo ""
echo "--- [2/2] Assembling kernel.img ---"

KNL_OFFSET=${KERNEL_BYTE_OFFSET}
BOOT_A_OFFSET=$((BOOT_A_START_BLOCK * BLOCK_SIZE))
BOOT_B_OFFSET=$((BOOT_B_START_BLOCK * BLOCK_SIZE))
APPFS_OFFSET=$((APPFS_START_BLOCK * BLOCK_SIZE))
TOTAL_SIZE=$((APPFS_OFFSET + APPFS_TEXT_SIZE))

echo "  kernel offset: 0x$(printf '%X' $KNL_OFFSET)"
echo "  appfs offset:  0x$(printf '%X' $APPFS_OFFSET)"
echo "  total size:    $TOTAL_SIZE bytes (0x$(printf '%X' $TOTAL_SIZE))"

# 创建 0xFF 填充的空白镜像 (NOR flash 擦除态)
TOTAL_BLOCKS=$(( (TOTAL_SIZE + 4095) / 4096 ))
tr '\000' '\377' < /dev/zero | dd of="$OUTPUT_BIN" bs=4096 count="$TOTAL_BLOCKS" 2>/dev/null
truncate -s "$TOTAL_SIZE" "$OUTPUT_BIN"

# 写入各分区
dd if="$BOOT_SEL_BIN" of="$OUTPUT_BIN" bs=1 seek=0               conv=notrunc 2>/dev/null
dd if="$BOOT_BIN"     of="$OUTPUT_BIN" bs=1 seek="$BOOT_A_OFFSET" conv=notrunc 2>/dev/null
dd if="$BOOT_BIN"     of="$OUTPUT_BIN" bs=1 seek="$BOOT_B_OFFSET" conv=notrunc 2>/dev/null
dd if="$KNL_BIN"      of="$OUTPUT_BIN" bs=1 seek="$KNL_OFFSET"    conv=notrunc 2>/dev/null
dd if="$APPFS_IMG"    of="$OUTPUT_BIN" bs=1 seek="$APPFS_OFFSET"  conv=notrunc 2>/dev/null

echo ""
echo "============================================"
echo "Done!"
echo "  kernel.img: $(stat -c%s "$OUTPUT_BIN") bytes"
echo "  appfs.img:  $APPFS_IMG_SIZE bytes"
echo ""
echo "  Layout:"
echo "    [0x00000 - 0x$(printf '%05X' $((BOOT_SEL_BLOCK_COUNT * BLOCK_SIZE - 1)))] boot_sel"
echo "    [0x$(printf '%05X' $BOOT_A_OFFSET) - 0x$(printf '%05X' $((BOOT_B_OFFSET - 1)))] bootstrap (boot_a)"
echo "    [0x$(printf '%05X' $BOOT_B_OFFSET) - 0x$(printf '%05X' $((BOOT_B_OFFSET + BOOT_B_BLOCK_COUNT * BLOCK_SIZE - 1)))] bootstrap (boot_b)"
echo "    [0x$(printf '%05X' $KNL_OFFSET) - 0x$(printf '%05X' $((APPFS_OFFSET - 1)))] mkrtos"
echo "    [0x$(printf '%05X' $APPFS_OFFSET) - 0x$(printf '%05X' $((TOTAL_SIZE - 1)))] appfs"
echo "============================================"
