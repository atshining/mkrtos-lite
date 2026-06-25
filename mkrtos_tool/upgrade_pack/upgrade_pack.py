#!/usr/bin/env python3
"""
upgrade_pack.py - MKRTOS 升级包打包工具

给原始固件二进制添加 mk_image_header_t (128 bytes)，生成可被
upgrade 命令识别的升级包文件。

用法:
  # 打包 bootloader 升级包
  python3 upgrade_pack.py --type boot --input bootstrap.bin \
      --output boot_v1.0.1.bin --version 1.0.1 \
      --target-addr 0x08001000 --target-max-size 0x3000

  # 打包 kernel 升级包
  python3 upgrade_pack.py --type kernel --input mkrtos.bin \
      --output kernel_v1.0.1.bin --version 1.0.1 \
      --target-addr 0x08009000 --target-max-size 0x80000

  # 打包 app 升级包 (原始 app 二进制)
  python3 upgrade_pack.py --type app --input myapp.bin \
      --output myapp_v1.0.0.bin --version 1.0.0 \
      --target-addr 0 --target-max-size 0x100000
"""

import argparse
import struct
import os
import sys
from datetime import datetime, timezone


# ============================================================
# 常量
# ============================================================

MAGIC = 0x4D4B524F  # "MKRO"
HEADER_VERSION = 1
HEADER_SIZE = 128

IMAGE_TYPE_BOOT   = 0
IMAGE_TYPE_KERNEL = 1
IMAGE_TYPE_APP    = 2

# CRC32 查找表 (与 upgrade_flags.h 一致, 多项式 0xedb88320)
CRC_TABLE = [
    0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
    0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
    0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
    0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
]


def crc32(data: bytes, crc: int = 0xFFFFFFFF) -> int:
    """计算 CRC32 (与 upgrade_flags.h 一致)"""
    for byte in data:
        crc = (crc >> 4) ^ CRC_TABLE[(crc ^ (byte >> 0)) & 0xF]
        crc = (crc >> 4) ^ CRC_TABLE[(crc ^ (byte >> 4)) & 0xF]
    return crc


def parse_version(version_str: str) -> int:
    """解析版本字符串 '1.0.1' → 0x00010001"""
    parts = version_str.split(".")
    if len(parts) != 3:
        print(f"Error: version must be MAJOR.MINOR.PATCH, got '{version_str}'",
              file=sys.stderr)
        sys.exit(1)
    try:
        major = int(parts[0])
        minor = int(parts[1])
        patch = int(parts[2])
    except ValueError:
        print(f"Error: invalid version '{version_str}'", file=sys.stderr)
        sys.exit(1)

    if major > 255 or minor > 255 or patch > 255:
        print(f"Error: version numbers must be 0-255", file=sys.stderr)
        sys.exit(1)

    return (major << 16) | (minor << 8) | patch


def parse_int(val: str) -> int:
    """解析整数 (支持 0x 前缀)"""
    if val.lower().startswith("0x"):
        return int(val, 16)
    return int(val)


def build_header(args, payload_size: int) -> bytes:
    """构建 mk_image_header_t"""
    image_type = {
        "boot": IMAGE_TYPE_BOOT,
        "kernel": IMAGE_TYPE_KERNEL,
        "app": IMAGE_TYPE_APP,
    }[args.type]

    version_num = parse_version(args.version)
    target_addr = parse_int(args.target_addr) if args.target_addr else 0
    target_size_max = parse_int(args.target_max_size) if args.target_max_size else 0xFFFFFFFF

    # 计算 payload CRC
    payload_crc = 0
    if payload_size > 0:
        with open(args.input, "rb") as f:
            payload_crc = crc32(f.read())

    build_date = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S")

    # 先用零填充 header_crc, 计算其他字段
    header = struct.pack(
        "<8I16s32s32s",  # 8 uint32 + 16 reserved + 32 version_str + 32 build_date
        MAGIC,
        HEADER_VERSION,
        HEADER_SIZE,
        image_type,
        version_num,
        payload_size,
        payload_crc,
        0,  # header_crc placeholder
        b"\x00" * 16,  # reserved
        args.version.encode("utf-8")[:31].ljust(32, b"\x00"),  # version_str
        build_date.encode("utf-8")[:31].ljust(32, b"\x00"),  # build_date
    )

    # 补充 target_addr 和 target_size_max (在 reserved 之后, 但我们的结构
    # 中它们在 reserved 之前。重新检查结构布局...)
    #
    # mk_image_header_t 布局:
    #   uint32_t magic;           // 0x00
    #   uint32_t hdr_version;     // 0x04
    #   uint32_t hdr_size;        // 0x08
    #   uint32_t image_type;      // 0x0C
    #   uint32_t image_version;   // 0x10
    #   uint32_t image_size;      // 0x14
    #   uint32_t payload_crc;     // 0x18
    #   uint32_t header_crc;      // 0x1C
    #   uint32_t target_addr;     // 0x20
    #   uint32_t target_size_max; // 0x24
    #   uint8_t  reserved[16];    // 0x28
    #   char     version_str[32]; // 0x38
    #   char     build_date[32];  // 0x58
    # = 0x78 = 120 bytes... 应该补齐到 128

    # 重新构建: 总共 128 bytes
    header = bytearray(128)

    # 填充字段
    struct.pack_into("<I", header, 0x00, MAGIC)
    struct.pack_into("<I", header, 0x04, HEADER_VERSION)
    struct.pack_into("<I", header, 0x08, HEADER_SIZE)
    struct.pack_into("<I", header, 0x0C, image_type)
    struct.pack_into("<I", header, 0x10, version_num)
    struct.pack_into("<I", header, 0x14, payload_size)
    struct.pack_into("<I", header, 0x18, payload_crc)
    # header_crc at 0x1C — placeholder 0 for now
    struct.pack_into("<I", header, 0x20, target_addr)
    struct.pack_into("<I", header, 0x24, target_size_max)
    # reserved[16] at 0x28 — already zero
    header[0x38:0x58] = args.version.encode("utf-8")[:31].ljust(32, b"\x00")
    header[0x58:0x78] = build_date.encode("utf-8")[:31].ljust(32, b"\x00")
    # bytes 0x78-0x7F — padding (already zero)

    # 计算 header_crc (该字段按 0)
    header_crc = crc32(bytes(header))
    struct.pack_into("<I", header, 0x1C, header_crc)

    return bytes(header)


def main():
    parser = argparse.ArgumentParser(
        description="MKRTOS upgrade pack tool — add mk_image_header to firmware binary")
    parser.add_argument("--type", required=True,
                        choices=["boot", "kernel", "app"],
                        help="Image type")
    parser.add_argument("--input", required=True,
                        help="Input raw firmware binary")
    parser.add_argument("--output", required=True,
                        help="Output upgrade package file")
    parser.add_argument("--version", required=True,
                        help="Firmware version (e.g. 1.0.1)")
    parser.add_argument("--target-addr", default="0",
                        help="Target flash address (hex, e.g. 0x08009000)")
    parser.add_argument("--target-max-size", default="0xFFFFFFFF",
                        help="Max target partition size (hex, e.g. 0x80000)")
    args = parser.parse_args()

    # 检查输入文件
    if not os.path.isfile(args.input):
        print(f"Error: input file not found: {args.input}", file=sys.stderr)
        sys.exit(1)

    payload_size = os.path.getsize(args.input)
    print(f"Input:  {args.input} ({payload_size} bytes)")
    print(f"Type:   {args.type}")
    print(f"Version: {args.version} (0x{parse_version(args.version):08X})")

    # 校验大小
    target_max = parse_int(args.target_max_size)
    if payload_size > target_max:
        print(f"Error: payload ({payload_size}) exceeds target max "
              f"({target_max})", file=sys.stderr)
        sys.exit(1)

    # 构建头部
    header = build_header(args, payload_size)

    # 写入输出文件
    with open(args.output, "wb") as f:
        f.write(header)

    # 追加 payload
    with open(args.input, "rb") as fin:
        with open(args.output, "ab") as fout:
            while True:
                chunk = fin.read(65536)
                if not chunk:
                    break
                fout.write(chunk)

    output_size = HEADER_SIZE + payload_size
    print(f"Output: {args.output} ({output_size} bytes = {HEADER_SIZE}B header "
          f"+ {payload_size}B payload)")
    print("Done.")


if __name__ == "__main__":
    main()
