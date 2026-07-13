#!/usr/bin/env python3
"""CCM4211 Flash 测试 — 手动调用 FLM 函数，定位 ProgramPage 失败原因"""
import os, sys, struct, time

from pyocd.core.helpers import ConnectHelper
from pyocd.flash.flash import Flash
from pyocd.core.memory_map import FlashRegion

FLM_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "ccm4211_spi_flash6_16M.FLM")

FLASH_START = 0x14000000
FLASH_SIZE  = 0x01000000
FLASH_PAGE  = 0x1000
RAM_START   = 0x20000000
RAM_SIZE    = 0x17000

def main():
    print("=== CCM4211 FLM 手动测试 ===")

    # 1. 连接
    print("\n[1] 连接目标...")
    session = ConnectHelper.session_with_chosen_probe(
        target_override='cortex_m',
        connect_mode='under-reset',
        frequency=200000,
    )

    try:
        with session:
            board = session.board
            target = board.target
            print(f"  已连接: {target.part_number}, CPUID: 0x{target.cpuid:08X}")

            # 2. 创建 Flash Region
            print(f"\n[2] 创建 Flash Region (0x{FLASH_START:08X}, {FLASH_SIZE//1024//1024}MB)...")
            flash_region = FlashRegion(
                name="CCM4211_SPI_Flash",
                start=FLASH_START,
                length=FLASH_SIZE,
                blocksize=FLASH_PAGE,
                is_boot_memory=True,
                is_default=True,
                algo=FLM_PATH,
                ramstart=RAM_START,
                ramsize=RAM_SIZE,
            )

            # 3. 初始化 Flash 操作对象
            flash = Flash(target, flash_region)
            flash.init(Flash.Operation.ERASE | Flash.Operation.PROGRAM)
            print("  Flash 初始化完成")

            # 4. 测试 Erase
            print(f"\n[3] EraseSector 测试 (0x{FLASH_START + 0x2000:08X})...")
            try:
                flash.erase(FLASH_START + 0x2000, FLASH_PAGE)
                print("  EraseSector: OK")
            except Exception as e:
                print(f"  EraseSector: FAILED - {e}")
                return

            # 5. 构建测试数据
            test_data = bytes([0xAA] * 256)  # 256 bytes of 0xAA
            test_addr = FLASH_START + 0x2000

            # 6. 测试 Program
            print(f"\n[4] ProgramPage 测试 (0x{test_addr:08X}, {len(test_data)} bytes)...")
            try:
                flash.program(test_addr, test_data)
                print("  ProgramPage: OK")
            except Exception as e:
                print(f"  ProgramPage: FAILED - {e}")

            # 7. 验证
            print(f"\n[5] 验证 (读回 0x{test_addr:08X})...")
            try:
                readback = target.read_memory_block8(test_addr, min(64, len(test_data)))
                if readback[:len(test_data)] == test_data:
                    print("  验证: OK (数据匹配)")
                else:
                    print(f"  验证: 不匹配!")
                    print(f"  期望: {test_data[:16].hex()}")
                    print(f"  实际: {bytes(readback[:16]).hex()}")
            except Exception as e:
                print(f"  验证: FAILED - {e}")

            flash.cleanup()
            print("\n=== 测试完成 ===")

    except Exception as e:
        print(f"\n连接/初始化失败: {e}")
        import traceback
        traceback.print_exc()

if __name__ == '__main__':
    main()
