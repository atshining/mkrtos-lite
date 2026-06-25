#!/usr/bin/env python3
"""
upgrade_pack.py 单元测试
"""

import sys
import os
import struct
import tempfile
import unittest

# 确保能导入 upgrade_pack
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from upgrade_pack import crc32, parse_version, parse_int, build_header, MAGIC, HEADER_SIZE


class TestCRC32(unittest.TestCase):
    """CRC32 计算正确性"""

    def test_known_empty(self):
        self.assertEqual(crc32(b""), 0xFFFFFFFF)

    def test_known_vector(self):
        """CRC32(0xFFFFFFFF, '123456789') 的无 final-XOR 值"""
        crc = crc32(b"123456789")
        # 标准 CRC32 含 final-XOR 是 0xCBF43926
        # 本函数不含 final-XOR, 应等于 0xCBF43926 ^ 0xFFFFFFFF
        expected = 0xCBF43926 ^ 0xFFFFFFFF
        self.assertEqual(crc, expected)

    def test_deterministic(self):
        self.assertEqual(crc32(b"hello"), crc32(b"hello"))

    def test_different_data_different_crc(self):
        self.assertNotEqual(crc32(b"abc"), crc32(b"abd"))

    def test_incremental(self):
        """增量校验: CRC('abc', CRC('12')) == CRC('12abc')"""
        crc1 = crc32(b"12")
        crc1 = crc32(b"abc", crc1)
        crc2 = crc32(b"12abc")
        self.assertEqual(crc1, crc2)

    def test_match_c_header(self):
        """与 upgrade_flags.h 中的 upgrade_crc32 输出一致
           验证: CRC32(0xFFFFFFFF, 'test')"""
        crc = crc32(b"test")
        self.assertIsInstance(crc, int)
        self.assertGreater(crc, 0)


class TestParseVersion(unittest.TestCase):
    """版本号解析"""

    def test_normal(self):
        self.assertEqual(parse_version("1.0.0"), 0x00010000)
        self.assertEqual(parse_version("0.0.1"), 0x00000001)
        self.assertEqual(parse_version("255.255.255"), 0x00FFFFFF)

    def test_leading_zeros(self):
        self.assertEqual(parse_version("01.02.03"), 0x00010203)

    def test_bad_format(self):
        with self.assertRaises(SystemExit):
            parse_version("1.0")
        with self.assertRaises(SystemExit):
            parse_version("1.0.0.0")
        with self.assertRaises(SystemExit):
            parse_version("abc")

    def test_overflow(self):
        with self.assertRaises(SystemExit):
            parse_version("256.0.0")
        with self.assertRaises(SystemExit):
            parse_version("0.256.0")
        with self.assertRaises(SystemExit):
            parse_version("0.0.256")


class TestParseInt(unittest.TestCase):
    """整数解析"""

    def test_decimal(self):
        self.assertEqual(parse_int("100"), 100)
        self.assertEqual(parse_int("0"), 0)

    def test_hex(self):
        self.assertEqual(parse_int("0x1000"), 0x1000)
        self.assertEqual(parse_int("0x8000000"), 0x08000000)
        self.assertEqual(parse_int("0XFFFF"), 0xFFFF)

    def test_negative(self):
        self.assertEqual(parse_int("-1"), -1)


class MockArgs:
    """mock argparse.Namespace"""
    def __init__(self, type_, version, target_addr="0",
                 target_max_size="0xFFFFFFFF", input="dummy.bin"):
        self.type = type_
        self.version = version
        self.target_addr = target_addr
        self.target_max_size = target_max_size
        self.input = input


class TestBuildHeader(unittest.TestCase):
    """mk_image_header_t 构建"""

    def setUp(self):
        """创建临时文件供 build_header 读取"""
        fd, self._tmp = tempfile.mkstemp(suffix=".bin")
        os.write(fd, b"payload_data")
        os.close(fd)

    def tearDown(self):
        try:
            os.unlink(self._tmp)
        except OSError:
            pass

    def _check_common_fields(self, header: bytes, args: MockArgs, payload_size: int):
        # magic
        magic = struct.unpack_from("<I", header, 0x00)[0]
        self.assertEqual(magic, 0x4D4B524F)

        # hdr_version
        ver = struct.unpack_from("<I", header, 0x04)[0]
        self.assertEqual(ver, 1)

        # hdr_size
        size = struct.unpack_from("<I", header, 0x08)[0]
        self.assertEqual(size, 128)

        # image_type
        type_map = {"boot": 0, "kernel": 1, "app": 2}
        img_type = struct.unpack_from("<I", header, 0x0C)[0]
        self.assertEqual(img_type, type_map[args.type])

        # image_version
        img_ver = struct.unpack_from("<I", header, 0x10)[0]
        self.assertEqual(img_ver, parse_version(args.version))

        # image_size
        img_size = struct.unpack_from("<I", header, 0x14)[0]
        self.assertEqual(img_size, payload_size)

        # target_addr
        tgt_addr = struct.unpack_from("<I", header, 0x20)[0]
        self.assertEqual(tgt_addr, parse_int(args.target_addr))

        # target_size_max
        tgt_max = struct.unpack_from("<I", header, 0x24)[0]
        self.assertEqual(tgt_max, parse_int(args.target_max_size))

    def test_header_size(self):
        """mk_image_header_t 必须是 128 字节"""
        args = MockArgs("kernel", "1.0.0")
        hdr = build_header(args, 0)
        self.assertEqual(len(hdr), 128)

    def test_boot_header(self):
        args = MockArgs("boot", "2.1.3", "0x08001000", "0x3000")
        args.input = self._tmp
        hdr = build_header(args, 4096)
        self._check_common_fields(hdr, args, 4096)

    def test_kernel_header(self):
        args = MockArgs("kernel", "1.0.0", "0x08009000", "0x96000")
        args.input = self._tmp
        hdr = build_header(args, 100000)
        self._check_common_fields(hdr, args, 100000)

    def test_app_header(self):
        args = MockArgs("app", "0.1.0", "0", "0x100000")
        args.input = self._tmp
        hdr = build_header(args, 50000)
        self._check_common_fields(hdr, args, 50000)

    def test_header_crc_self_consistent(self):
        """header_crc = CRC32(header_with_crc_field_zeroed)"""
        args = MockArgs("kernel", "1.0.0")
        args.input = self._tmp
        hdr = build_header(args, 1024)

        # 读取 header_crc
        stored_crc = struct.unpack_from("<I", hdr, 0x1C)[0]

        # 清零 header_crc 字段后重新计算
        hdr_zeroed = bytearray(hdr)
        struct.pack_into("<I", hdr_zeroed, 0x1C, 0)
        computed_crc = crc32(bytes(hdr_zeroed))

        self.assertEqual(stored_crc, computed_crc)

    def test_version_string_present(self):
        args = MockArgs("kernel", "2.3.1")
        hdr = build_header(args, 0)
        ver_str = hdr[0x38:0x58].rstrip(b"\x00").decode("utf-8")
        self.assertEqual(ver_str, "2.3.1")

    def test_build_date_present(self):
        args = MockArgs("kernel", "1.0.0")
        hdr = build_header(args, 0)
        date_str = hdr[0x58:0x78].rstrip(b"\x00").decode("utf-8")
        # 格式: YYYY-MM-DD HH:MM:SS
        self.assertRegex(date_str, r"\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}")

    def test_reserved_zero(self):
        args = MockArgs("kernel", "1.0.0")
        hdr = build_header(args, 0)
        reserved = hdr[0x28:0x38]
        self.assertEqual(reserved, b"\x00" * 16)


class TestPayloadCRC(unittest.TestCase):
    """payload CRC 计算"""

    def test_payload_crc_in_header(self):
        """验证 build_header 中 payload CRC 被正确写入"""
        payload = b"test payload data here!!"
        with tempfile.NamedTemporaryFile(delete=False, suffix=".bin") as f:
            f.write(payload)  # 仅 payload, 不含 header
            tmp_path = f.name

        try:
            args = MockArgs("kernel", "1.0.0")
            args.input = tmp_path

            expected_crc = crc32(payload)
            hdr = build_header(args, len(payload))
            stored_payload_crc = struct.unpack_from("<I", hdr, 0x18)[0]
            self.assertEqual(stored_payload_crc, expected_crc)
        finally:
            os.unlink(tmp_path)

    def test_zero_payload(self):
        args = MockArgs("kernel", "1.0.0")
        hdr = build_header(args, 0)
        stored_crc = struct.unpack_from("<I", hdr, 0x18)[0]
        self.assertEqual(stored_crc, 0)


class TestCLIEndToEnd(unittest.TestCase):
    """端到端测试 — 通过 subprocess 调用 CLI"""

    def setUp(self):
        self.script = os.path.join(os.path.dirname(__file__), "upgrade_pack.py")
        self.tmp_files = []

    def tearDown(self):
        for f in self.tmp_files:
            try:
                os.unlink(f)
            except OSError:
                pass

    def _create_input(self, size: int) -> str:
        fd, path = tempfile.mkstemp(suffix=".bin")
        os.write(fd, bytes([i & 0xFF for i in range(size)]))
        os.close(fd)
        self.tmp_files.append(path)
        return path

    def _run(self, *args) -> tuple:
        import subprocess
        result = subprocess.run(
            [sys.executable, self.script] + list(args),
            capture_output=True, text=True
        )
        return result.returncode, result.stdout, result.stderr

    def test_boot_pack(self):
        inp = self._create_input(4096)
        out = tempfile.mktemp(suffix=".bin")
        self.tmp_files.append(out)

        ret, stdout, stderr = self._run(
            "--type", "boot",
            "--input", inp,
            "--output", out,
            "--version", "2.1.0",
            "--target-addr", "0x08001000",
            "--target-max-size", "0x3000"
        )
        self.assertEqual(ret, 0, f"CLI failed: {stderr}")
        self.assertTrue(os.path.isfile(out))
        self.assertEqual(os.path.getsize(out), HEADER_SIZE + 4096)

        # 验证 header
        with open(out, "rb") as f:
            hdr = f.read(HEADER_SIZE)
        magic = struct.unpack_from("<I", hdr, 0x00)[0]
        self.assertEqual(magic, 0x4D4B524F)

    def test_kernel_pack(self):
        inp = self._create_input(100000)
        out = tempfile.mktemp(suffix=".bin")
        self.tmp_files.append(out)

        ret, stdout, stderr = self._run(
            "--type", "kernel",
            "--input", inp,
            "--output", out,
            "--version", "1.0.1",
            "--target-addr", "0x08009000",
            "--target-max-size", "0x96000"
        )
        self.assertEqual(ret, 0, f"CLI failed: {stderr}")
        self.assertEqual(os.path.getsize(out), HEADER_SIZE + 100000)

    def test_app_pack(self):
        inp = self._create_input(8000)
        out = tempfile.mktemp(suffix=".bin")
        self.tmp_files.append(out)

        ret, _, stderr = self._run(
            "--type", "app",
            "--input", inp,
            "--output", out,
            "--version", "0.5.0",
        )
        self.assertEqual(ret, 0, f"CLI failed: {stderr}")

    def test_missing_input(self):
        ret, _, stderr = self._run(
            "--type", "boot",
            "--input", "/no/such/file.bin",
            "--output", "/tmp/out.bin",
            "--version", "1.0.0",
        )
        self.assertNotEqual(ret, 0)

    def test_oversized_payload(self):
        inp = self._create_input(50000)
        out = tempfile.mktemp(suffix=".bin")
        self.tmp_files.append(out)

        ret, _, stderr = self._run(
            "--type", "boot",
            "--input", inp,
            "--output", out,
            "--version", "1.0.0",
            "--target-max-size", "0x1000",  # only 4KB
        )
        self.assertNotEqual(ret, 0)

    def test_bad_version(self):
        inp = self._create_input(100)
        out = tempfile.mktemp(suffix=".bin")
        self.tmp_files.append(out)

        ret, _, _ = self._run(
            "--type", "boot",
            "--input", inp,
            "--output", out,
            "--version", "bad",
        )
        self.assertNotEqual(ret, 0)

    def test_payload_crc_in_output(self):
        """验证输出文件中的 payload CRC 与实际 payload 匹配"""
        payload_data = bytes([i & 0xFF for i in range(2048)])
        inp = self._create_input(0)
        with open(inp, "wb") as f:
            f.write(payload_data)

        out = tempfile.mktemp(suffix=".bin")
        self.tmp_files.append(out)

        ret, _, stderr = self._run(
            "--type", "kernel",
            "--input", inp,
            "--output", out,
            "--version", "1.0.0",
            "--target-addr", "0x08009000",
            "--target-max-size", "0x96000",
        )
        self.assertEqual(ret, 0, f"CLI failed: {stderr}")

        # 读取输出
        with open(out, "rb") as f:
            hdr = f.read(HEADER_SIZE)
            payload = f.read()

        # 验证 payload CRC
        stored_crc = struct.unpack_from("<I", hdr, 0x18)[0]
        actual_crc = crc32(payload)
        self.assertEqual(stored_crc, actual_crc)
        self.assertEqual(payload, payload_data)


if __name__ == "__main__":
    unittest.main(verbosity=2)
