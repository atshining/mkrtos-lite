message("========use armv7_8.cmake")

if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(MKRTOS_OPT_FLAGS "-Os -DNDEBUG")
    set(MKRTOS_DBG_FLAGS "-g3 ")
else()
    set(MKRTOS_OPT_FLAGS "-O0")
    set(MKRTOS_DBG_FLAGS "-g3 -fstack-usage")
endif()

#
# ISA 宏 — Cortex-M33 是 ARMv8-M Mainline，其余 Cortex-M3/M4/M7 是 ARMv7-M。
# 该宏用于选择 CMSIS 核心头（core_cm3.h vs core_cm33.h）与 MPU 版本。
#
if(${CONFIG_ARCH} STREQUAL "cortex-m33")
    set(MKRTOS_ARCH_DEFINE "-D__ARM_ARCH_8M_MAIN__")
else()
    set(MKRTOS_ARCH_DEFINE "-D__ARM_ARCH_7M__")
endif()

set(CMAKE_C_FLAGS "-mcpu=${CONFIG_ARCH} ${MKRTOS_OPT_FLAGS} ${MKRTOS_DBG_FLAGS} -mfloat-abi=${CONFIG_FLOAT_TYPE} -mthumb  -DMKRTOS \
-std=gnu11 -ffunction-sections -fdata-sections -fno-builtin -Wall \
-nostartfiles -nodefaultlibs -nostdlib -nostdinc \
-fno-stack-protector -Wno-unused-but-set-variable -Wno-unused-function -Wno-parentheses -Wno-volatile-register-var -Wno-unused-variable -Wno-maybe-uninitialized \
-Wl,--gc-section ${MKRTOS_ARCH_DEFINE} -Werror \
-include ${CMAKE_BINARY_DIR}/autoconf.h \
" CACHE STRING "" FORCE)

set(CMAKE_CXX_FLAGS "-mcpu=${CONFIG_ARCH} ${MKRTOS_OPT_FLAGS} ${MKRTOS_DBG_FLAGS} -mfloat-abi=${CONFIG_FLOAT_TYPE} -mthumb -DMKRTOS -std=c++11 \
-fmessage-length=0 -Xlinker --print-map -Wall -W -fno-stack-protector -Wall \
   ${MKRTOS_ARCH_DEFINE}  \
-ffunction-sections -fdata-sections -fno-builtin -nostartfiles -nodefaultlibs -nostdlib -nostdinc -Xlinker \
-include ${CMAKE_BINARY_DIR}/autoconf.h \
" CACHE STRING "" FORCE)

set(CMAKE_ASM_FLAGS "-mcpu=${CONFIG_ARCH} ${MKRTOS_OPT_FLAGS} ${MKRTOS_DBG_FLAGS} -mfloat-abi=${CONFIG_FLOAT_TYPE} -mthumb -DMKRTOS \
-std=gnu11 -ffunction-sections -fdata-sections -fno-builtin -Wall \
-nostartfiles -nodefaultlibs -nostdlib -nostdinc -Xlinker  -fno-stack-protector  ${MKRTOS_ARCH_DEFINE} \
        -Wa,-mimplicit-it=thumb \
-include ${CMAKE_BINARY_DIR}/autoconf.h \
" CACHE STRING "" FORCE)

#
# FPU 编译选项 — 由 Kconfig CONFIG_FLOAT_TYPE 自动控制
#
# Kconfig 中 CPU_HAS_FPU 根据芯片型号自动识别：
#   CPU_HAS_FPU=y → CONFIG_FLOAT_TYPE="softfp" → 启用 FPU 指令 + 惰性上下文
#   CPU_HAS_FPU=n → CONFIG_FLOAT_TYPE="soft"    → 纯软件浮点
#
# MKRTOS_USE_FPU 由 CMake 根据 FLOAT_TYPE 自动定义，无需手动配置。
#
if (NOT ${CONFIG_FLOAT_TYPE} STREQUAL "soft")
    # FPU 类型默认 fpv4-sp-d16（Cortex-M4 单精度 16 寄存器）。
    # 若芯片使用其他 FPU（如 Cortex-M7 的 fpv5-sp-d16），
    # 可在 Kconfig 中添加 CONFIG_FPU_TYPE 并在下方使用。
    if (NOT DEFINED CONFIG_FPU_TYPE)
        set(CONFIG_FPU_TYPE "fpv4-sp-d16")
    endif()

    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DMKRTOS_USE_FPU -mfpu=${CONFIG_FPU_TYPE} ")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -DMKRTOS_USE_FPU -mfpu=${CONFIG_FPU_TYPE} ")
    set(CMAKE_ASM_FLAGS "${CMAKE_ASM_FLAGS} -DMKRTOS_USE_FPU -mfpu=${CONFIG_FPU_TYPE} ")

    # 注意：fpv4-sp-d16 / fpv5-sp-d16 仅有 16 个单精度寄存器（s0-s15），
    # 无需 MKRTOS_FPU_EXTENDED_REGS。若使用 32 寄存器 FPU（如 fpv5-d16），
    # 需定义 -DMKRTOS_FPU_EXTENDED_REGS 以启用 PendSV 中 s16-s31 保存/恢复。
endif()

