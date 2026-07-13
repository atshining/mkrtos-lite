#!/bin/bash

# GD32F527Z-START (GD32F527ZST7, Cortex-M33/ARMv8-M) 编译脚本
#
# 使用前设置交叉编译工具链:
#   export TOOLCHAIN=/path/to/arm-gnu-toolchain-<ver>/bin/
# 例如:
#   export TOOLCHAIN=$HOME/arm-gnu-toolchain-13.3.rel1-x86_64-arm-none-eabi/bin/

if [ -z "$TOOLCHAIN" ]; then
    echo "错误: 请先设置 TOOLCHAIN 环境变量"
    echo "  export TOOLCHAIN=/path/to/arm-none-eabi/bin/"
    exit 1
fi

export CONFIG_NAME=ats_hmi_80480_001_defconfig
export CROSS_COMPILE_NAME=arm-none-eabi-

# 编译类型：默认 Debug
BUILD_TYPE="${1:-Debug}"
case "${BUILD_TYPE,,}" in
    debug)
        BUILD_TYPE="Debug"
        ;;
    release)
        BUILD_TYPE="Release"
        ;;
    -h|--help)
        echo "Usage: $0 [Debug|Release]"
        echo "  Debug   - 编译 Debug 版本（-O0 -g3，默认）"
        echo "  Release - 编译 Release 版本（-Os -DNDEBUG）"
        exit 0
        ;;
    *)
        echo "错误: 未知编译类型 '${1}'，仅支持 Debug 或 Release"
        echo "Usage: $0 [Debug|Release]"
        exit 1
        ;;
esac

PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"

set -e -x
mkdir -p build
cd build
cmake -G Ninja -DCMAKE_BUILD_TYPE=${BUILD_TYPE} ../
ninja
cmake --install .
cd "$PROJECT_DIR"
bash mkrtos_img/package_img.sh
