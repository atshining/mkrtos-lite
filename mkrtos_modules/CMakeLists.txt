#
# mkrtos_modules/CMakeLists.txt — 内核模块构建集成
#
# 每个模块在子目录中独立编译为 PIC ELF,
# 然后通过 module_pack.py 打包为 .mod 文件,
# 最后 install 到 mkrtos_img/modules/ 供 AppFS 打包。
#

if(NOT CONFIG_MODULE)
    return()
endif()

message(STATUS "Module build: enabled")

# 模块子目录列表
add_subdirectory(demo_hello)
add_subdirectory(demo_gvar)
add_subdirectory(demo_test)
# add_subdirectory(demo_chardev)  -- 后续添加
