#!/usr/bin/env python3
"""
CCM4211 Flash 验证 — 读回 flash 前 64B 对比文件
用法: python3 verify_flash.py <addr> <file>
"""
import sys, os, struct

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
from ccm4211_flash import _xip_enable
from pyocd.core.helpers import ConnectHelper

FLASH_BASE = 0x14000000
VERIFY_SIZE = 64


def verify(addr, filepath):
    s = ConnectHelper.session_with_chosen_probe(
        target_override='cortex_m', connect_mode='under-reset', frequency=200000)
    with s:
        t = s.board.target
        _xip_enable(t, FLASH_BASE)

        # _NA wrapper: 逐字读 (绕过 DAPLink 批量读限制)
        class _NA:
            def __init__(self, ap): self._ap = ap
            def read_memory(self, a, s=32, n=True, **k): return self._ap._read_memory(a, s, n)
            def read_memory_block8(self, a, sz, **k):
                ap = self._ap; r = []
                for i in range(0, sz, 4):
                    w = ap._read_memory(a + i, 32)
                    r.extend([w & 0xFF, (w >> 8) & 0xFF, (w >> 16) & 0xFF, (w >> 24) & 0xFF])
                return r[:sz]
        for ap in t.aps.values():
            if ap:
                na = _NA(ap)
                ap.read_memory = na.read_memory
                ap.read_memory_block8 = na.read_memory_block8

        flash_data = bytes(t.read_memory_block8(addr, VERIFY_SIZE))

    with open(filepath, 'rb') as f:
        file_data = f.read()[:VERIFY_SIZE]

    ok = flash_data == file_data
    if ok:
        print(f"  ✅ 验证通过 (前{VERIFY_SIZE}B @ 0x{addr:08X})")
    else:
        print(f"  ❌ 验证失败 (前{VERIFY_SIZE}B @ 0x{addr:08X})")
        for i in range(0, VERIFY_SIZE, 16):
            f = flash_data[i:i+16].hex()
            e = file_data[i:i+16].hex()
            mark = "✅" if f == e else "❌"
            print(f"    {mark} 0x{i:04X}: flash={f}")
            if f != e:
                print(f"         file ={e}")
    return ok


if __name__ == '__main__':
    if len(sys.argv) < 3:
        print(f"用法: {sys.argv[0]} <addr> <file>")
        sys.exit(1)

    addr = int(sys.argv[1], 0)
    filepath = sys.argv[2]
    ok = verify(addr, filepath)
    sys.exit(0 if ok else 1)
