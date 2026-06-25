cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} \
    -Werror \
    -Wno-unused-parameter \
    -Wno-unused-function \
    -Wno-unused-variable \
    -Wno-deprecated \
    -Wno-unused-but-set-variable \
    -Os \
")

include_directories(${CMAKE_SOURCE_DIR}/)
include_directories(${CMAKE_SOURCE_DIR}/mkrtos_boot/inc)

# bootstrap (boot_a/boot_b) 源文件 — 排除 boot_sel.c
# flash_write & spi_read_min 已移至 bsp/stm32f205rft6/
file(GLOB deps *.c lib/*.c src/*.c)
list(REMOVE_ITEM deps ${CMAKE_CURRENT_SOURCE_DIR}/src/boot_sel.c)

if(${CONFIG_CPU_TYPE} STREQUAL "stm32f205rft6")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -DUSE_STDPERIPH_DRIVER")
    file(GLOB bsp_src ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/STM32F2xx_StdPeriph_Driver/src/*.c)
    list(APPEND deps ${bsp_src})
    include_directories(
        ${CMAKE_SOURCE_DIR}/mkrtos_boot/bsp/${CONFIG_CPU_TYPE}

        ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/STM32F2xx_StdPeriph_Driver/inc
        ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/CMSIS/Include
        ${CMAKE_SOURCE_DIR}/mkrtos_bsp/STM32/STM32F2xx_StdPeriph_Lib_V1.1.0/Libraries/CMSIS/Device/ST/STM32F2xx/Include
    )

    # === 分区表代码生成 ===
    set(PARTITION_CSV     ${CMAKE_SOURCE_DIR}/mkrtos_configs/${CONFIG_BOARD_NAME}_partitions.csv)
    set(PARTITION_GEN_INC ${CMAKE_BINARY_DIR}/generated/partition_table.inc)
    set(PARTITION_GEN_SH  ${CMAKE_BINARY_DIR}/generated/partition_vars.sh)
    set(PARTITION_GEN_PY  ${CMAKE_SOURCE_DIR}/mkrtos_tool/partition_gen/gen_partition_table.py)

    add_custom_command(
        OUTPUT ${PARTITION_GEN_INC} ${PARTITION_GEN_SH}
        COMMAND ${PYTHON_EXECUTABLE} ${PARTITION_GEN_PY}
            --csv ${PARTITION_CSV}
            --autoconf ${CMAKE_BINARY_DIR}/autoconf.h
            --output-inc ${PARTITION_GEN_INC}
            --output-sh ${PARTITION_GEN_SH}
        DEPENDS ${PARTITION_CSV} ${PARTITION_GEN_PY} ${CMAKE_BINARY_DIR}/autoconf.h
        COMMENT "Generating partition table from CSV..."
    )

    add_subdirectory(bsp/${CONFIG_CPU_TYPE})

    # 让 boot_bsp 能找到生成的 partition_table.inc
    target_include_directories(boot_bsp PRIVATE ${CMAKE_BINARY_DIR}/generated)

    # 确保分区表在编译 boot_bsp 前已生成
    add_custom_target(gen_partition_table DEPENDS ${PARTITION_GEN_INC} ${PARTITION_GEN_SH})
    add_dependencies(boot_bsp gen_partition_table)

    set(LINKS_FLAGS " --gc-section ")
endif()

# ================================================================
# boot_sel (选择器) — CONFIG_BOOTSEL_TEXT_SIZE @ 0x08000000, 永不升级
# ================================================================
# 类似 boot_link_file_dump, 从 link_sel.lds.S 模板生成 link_sel.lds
add_custom_target(
    boot_sel_link_file_dump ALL
    COMMAND
    ${CMAKE_C_COMPILER}
    -include ${CMAKE_SOURCE_DIR}/build/autoconf.h
    -E -P -<${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link_sel.lds.S>
    ${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link_sel.lds
    DEPENDS ${CMAKE_BINARY_DIR}/autoconf.h
)

add_executable(boot_sel.elf
    ${CMAKE_CURRENT_SOURCE_DIR}/src/boot_sel.c
    ${CMAKE_CURRENT_SOURCE_DIR}/bsp/${CONFIG_CPU_TYPE}/startup_sel.S
)
set_target_properties(boot_sel.elf PROPERTIES
    LINK_FLAGS "-T ${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link_sel.lds ${LINKS_FLAGS}"
)
add_dependencies(boot_sel.elf boot_sel_link_file_dump)
target_link_libraries(
    boot_sel.elf
    ${GCC_LIB_PATH}/libgcc.a
)

add_custom_target(
    boot_sel_dump ALL
    COMMAND ${CMAKE_OBJCOPY} -O binary -S boot_sel.elf boot_sel.bin
    COMMAND ${CMAKE_SIZE} boot_sel.elf
    COMMAND ${CMAKE_COMMAND} -E copy boot_sel.bin ${CMAKE_SOURCE_DIR}/build/output/boot_sel
    COMMAND ${CMAKE_COMMAND} -E copy boot_sel.elf ${CMAKE_SOURCE_DIR}/build/output/boot_sel.elf
)
add_dependencies(boot_sel_dump boot_sel.elf)

# ================================================================
# bootstrap (boot_a/boot_b) — 12KB
# ================================================================
add_executable(bootstrap.elf ${deps})

set_target_properties(bootstrap.elf PROPERTIES LINK_FLAGS "-T ${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link.lds ${LINKS_FLAGS} ")

add_custom_target(
    boot_link_file_dump ALL
    COMMAND
    ${CMAKE_C_COMPILER}
    -include ${CMAKE_SOURCE_DIR}/build/autoconf.h
    -E -P -<${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link.lds.S>
    ${CMAKE_CURRENT_LIST_DIR}/bsp/${CONFIG_CPU_TYPE}/link.lds
)

target_link_libraries(
    bootstrap.elf
    --whole-archive
    boot_bsp
    --no-whole-archive
    ${GCC_LIB_PATH}/libgcc.a
)

file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/build/output)

file(MAKE_DIRECTORY ${CMAKE_SOURCE_DIR}/build/output/cpio)

add_custom_target(
    bootstrap_dump ALL
    COMMAND
    ${CMAKE_OBJCOPY} -O binary -S bootstrap.elf bootstrap.bin
    COMMAND
    ${CMAKE_COMMAND} -E copy bootstrap.bin ${CMAKE_SOURCE_DIR}/build/output/bootstrap
    COMMAND
    ${CMAKE_COMMAND} -E copy bootstrap.elf ${CMAKE_SOURCE_DIR}/build/output/bootstrap.elf
    COMMAND
    ${CMAKE_SIZE} bootstrap.elf
)

# execute_process( COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/build/include)
add_dependencies(bootstrap_dump bootstrap.elf)
add_dependencies(bootstrap.elf boot_bsp)
add_dependencies(bootstrap.elf boot_link_file_dump)

# install: 将 elf 和 bin 安装到 mkrtos_img/bin 目录
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/bootstrap.bin PROPERTIES GENERATED TRUE)
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/boot_sel.bin PROPERTIES GENERATED TRUE)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/bootstrap.bin
    ${CMAKE_CURRENT_BINARY_DIR}/bootstrap.elf
    ${CMAKE_CURRENT_BINARY_DIR}/boot_sel.bin
    ${CMAKE_CURRENT_BINARY_DIR}/boot_sel.elf
  DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/bin
)