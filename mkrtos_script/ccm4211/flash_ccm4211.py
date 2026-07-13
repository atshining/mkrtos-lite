#!/usr/bin/env python3
"""
CCM4211 Flash 下载工具 — 注册自定义 target + 使用 pyOCD FileProgrammer
用法: python3 mkrtos_script/ccm4211/flash_ccm4211.py <firmware.elf>
      python3 mkrtos_script/ccm4211/flash_ccm4211.py <firmware.bin> <addr>
"""
import sys, os

# ---- 0. 在导入 pyocd 之前注册 CCM4211 target ----
_target_dir = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, _target_dir)
from ccm4211_target import register
register()

# ---- 1. pyocd 连接和烧录 ----
from pyocd.core.helpers import ConnectHelper
from pyocd.flash.file_programmer import FileProgrammer

STLINK_ID = "63004500050000543931574E"

def main():
    if len(sys.argv) < 2:
        print(f"用法: {sys.argv[0]} <firmware.elf>")
        print(f"      {sys.argv[0]} <firmware.bin> <addr>")
        sys.exit(1)

    path = sys.argv[1]
    base_addr = int(sys.argv[2], 0) if len(sys.argv) > 2 else None

    print("连接 CCM4211...")
    session = ConnectHelper.session_with_chosen_probe(
        unique_id=STLINK_ID,
        target_override='ccm4211',  # 自定义 target!
        connect_mode='under-reset',
        frequency=200000,
    )

    with session:
        board = session.board
        target = board.target
        print(f"已连接: {target.part_number}")

        # 用 pyOCD 内置 FileProgrammer
        programmer = FileProgrammer(session)
        if path.endswith('.elf'):
            programmer.program(path)
        elif path.endswith('.bin'):
            programmer.program(path, base_addr=base_addr)
        else:
            print("不支持的文件格式")
            sys.exit(1)

        print("烧录完成!")


if __name__ == '__main__':
    main()
