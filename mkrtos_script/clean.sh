#!/bin/bash

set -e

# 定位项目根目录（脚本位于 mkrtos_script/ 下）
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

echo "Cleaning build artifacts..."

# 清理 cmake 构建目录
if [ -d "$PROJECT_DIR/build" ]; then
    rm -rf "$PROJECT_DIR/build"
    echo "  removed build/"
fi

# 清理镜像打包临时文件（bin/out/app 目录内容为构建产物）
if [ -d "$PROJECT_DIR/mkrtos_img" ]; then
    for sub in bin out app; do
        if [ -d "$PROJECT_DIR/mkrtos_img/$sub" ]; then
            # 使用 find 避免空目录下 glob 匹配失败触发 set -e
            find "$PROJECT_DIR/mkrtos_img/$sub" -mindepth 1 -maxdepth 1 -exec rm -rf {} + 2>/dev/null || true
            echo "  cleaned mkrtos_img/$sub/"
        fi
    done
fi

# 清理 appfs_pack 工具构建目录
if [ -d "$PROJECT_DIR/mkrtos_tool/appfs_pack/build" ]; then
    rm -rf "$PROJECT_DIR/mkrtos_tool/appfs_pack/build"
    echo "  removed mkrtos_tool/appfs_pack/build"
fi

# 清理 Python __pycache__ 目录
find "$PROJECT_DIR" -type d -name "__pycache__" -exec rm -rf {} + 2>/dev/null || true
echo "  cleaned __pycache__ directories"

# 清理生成的链接脚本
if [ -f "$PROJECT_DIR/mkrtos_knl/stm32_link.lds" ]; then
    rm -f "$PROJECT_DIR/mkrtos_knl/stm32_link.lds"
    echo "  removed mkrtos_knl/stm32_link.lds"
fi

# 清理缓存文件
rm -f "$PROJECT_DIR/.cache"
echo "  removed .cache"

echo "Done."
