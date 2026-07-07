#!/bin/bash

# 编译前请自行 export TOOLCHAIN，例如:
#   export TOOLCHAIN=/opt/toolchain/gcc-arm-none-eabi-10.3-2021.10/bin/

if [ -z "$TOOLCHAIN" ]; then
    echo "错误: 请先设置 TOOLCHAIN 环境变量"
    echo "  export TOOLCHAIN=/path/to/arm-none-eabi/bin/"
    exit 1
fi

#STM32F205RFT6
export CONFIG_NAME=netduino2_defconfig
export CROSS_COMPILE_NAME=arm-none-eabi-

# 编译类型：默认 Debug，可传入 Debug/Release 参数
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
