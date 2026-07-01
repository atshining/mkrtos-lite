cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} ")
file(
    GLOB deps
    *.c
)

add_executable(
    test.elf
    ${deps}
    ${START_SRC}
)
target_link_libraries(
    test.elf
    PUBLIC
    c
)
target_link_directories(
    test.elf
    PUBLIC
    ${GCC_LIB_PATH}
)
target_link_libraries(
    test.elf
    PUBLIC
    ${GCC_LIB_PATH}/libgcc.a
)
target_include_directories(
    test.elf
    PUBLIC
)
add_dependencies(
    test.elf
    c
)
set_target_properties(
    test.elf PROPERTIES LINK_FLAGS
    "-T ${CMAKE_CURRENT_LIST_DIR}/../link.lds -pie --gc-section  -no-dynamic-linker "
    #--no-warn-rwx-segments
)
add_custom_target(
    test_dump ALL
    COMMAND
    ${CMAKE_OBJCOPY} -O binary -S test.elf test.bin
    COMMAND
    ${CMAKE_COMMAND} -E copy  test.bin ${CMAKE_SOURCE_DIR}/build/output/test
    COMMAND
    ${CMAKE_COMMAND} -E copy  test.elf ${CMAKE_SOURCE_DIR}/build/output/test.elf
    COMMAND
    ${CMAKE_SIZE} test.elf
)

add_dependencies(test_dump test.elf)

# install: 将 elf 和 bin 安装到 mkrtos_img/bin 目录
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/test.bin PROPERTIES GENERATED TRUE)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/test.bin
  DESTINATION ${CMAKE_SOURCE_DIR}/mkrtos_img/app
)

 