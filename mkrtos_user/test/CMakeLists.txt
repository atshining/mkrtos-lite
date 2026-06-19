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
)

add_dependencies(test_dump test.elf)
 