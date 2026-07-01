cmake_minimum_required(VERSION 3.13)

# set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Os")

file(GLOB deps *.c)

add_executable(fault_test.elf ${deps} ${START_SRC})
target_link_libraries(fault_test.elf PUBLIC c  ${GCC_LIB_PATH}/libgcc.a)
target_link_directories(fault_test.elf PUBLIC ${GCC_LIB_PATH})

add_dependencies(fault_test.elf c)

set_target_properties(fault_test.elf PROPERTIES LINK_FLAGS
    "-T ${CMAKE_CURRENT_LIST_DIR}/../../link.lds -pie --gc-section -no-dynamic-linker")

add_custom_target(fault_test_dump ALL
    COMMAND ${CMAKE_OBJCOPY} -O binary -S fault_test.elf fault_test.bin
    COMMAND ${CMAKE_COMMAND} -E copy fault_test.bin ${CMAKE_SOURCE_DIR}/build/output/fault_test
    COMMAND ${CMAKE_COMMAND} -E copy fault_test.elf ${CMAKE_SOURCE_DIR}/build/output/fault_test.elf
    COMMAND ${CMAKE_SIZE} fault_test.elf)

add_dependencies(fault_test_dump fault_test.elf)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/fault_test.bin
    DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/app)
