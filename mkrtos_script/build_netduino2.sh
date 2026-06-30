#!/bin/bash

# export TOOLCHAIN=/home/h_zhangzheng/gcc-arm-10.3-2021.07-x86_64-arm-none-eabi/bin/
# export TOOLCHAIN_LIB=/home/h_zhangzheng/gcc-arm-10.3-2021.07-x86_64-arm-none-eabi/lib/gcc/arm-none-eabi/10.3.1/thumb/v7-m/nofp

export TOOLCHAIN=/home/zhangzheng/toolchains/gcc-arm-10.3-2021.07-x86_64-arm-none-eabi/bin/
# export TOOLCHAIN_LIB=/home/zhangzheng/toolchains/gcc-arm-10.3-2021.07-x86_64-arm-none-eabi/lib/gcc/arm-none-eabi/10.3.1/thumb/v7-m/nofp

#STM32F205RFT6
export CONFIG_NAME=netduino2_defconfig
export CROSS_COMPILE_NAME=arm-none-eabi-

PROJECT_DIR="$(cd "$(dirname "$0")/.." && pwd)"

set -e -x
mkdir -p build
cd build
cmake -G Ninja ../
ninja  && cmake --install .
cd "$PROJECT_DIR"
bash mkrtos_img/package_img.sh
