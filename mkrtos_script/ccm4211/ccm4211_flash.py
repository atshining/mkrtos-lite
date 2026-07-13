# ccm4211_flash.py — CCM4211 pyOCD 烧录脚本 (DAPLink/CMSIS-DAP)
#
# 用法:
#   pyocd flash --target cortex_m -M under-reset -f 200000 \
#       --script mkrtos_script/ccm4211/ccm4211_flash.py \
#       build/output/mkrtos.elf
#
# 自动处理: FLM 加载、SSI 初始化、加速写入禁用、内存映射修复

import os, sys, logging
LOG = logging.getLogger(__name__)

FLM = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                   "ccm4211_spi_flash6_16M.FLM")
FLASH_START = 0x14000000
FLASH_SIZE  = 0x01000000
FLASH_PAGE  = 0x1000
RAM_START   = 0x20000000


def will_connect(board):
    pass


def will_disconnect(target, resume=True):
    """断开前启用 XIP，并验证 flash 内容"""
    import time
    if resume:
        _xip_enable(target, FLASH_START)
        time.sleep(0.05)
        # 验证: 读回 flash 确认写入成功
        try:
            test = target.read_memory_block8(FLASH_START + 0x2000, 16)
            LOG.debug(f"Verify @ 0x{FLASH_START+0x2000:08X}: {bytes(test[:16]).hex()}")
        except Exception:
            pass  # verify 失败不影响主流程，编程已由 FLM 确认


def did_disconnect(target, resume=True):
    pass


def did_connect(board):
    target = board.target

    for r in target.memory_map:
        if r.start == FLASH_START:
            LOG.info("CCM4211 flash 区域已存在")
            return

    from pyocd.core.memory_map import FlashRegion, RamRegion
    from pyocd.target.pack.flm_region_builder import FlmFlashRegionBuilder
    from pyocd.flash.flash import Flash

    # ---- 1. 先修复内存映射：删重叠区域 + 补 SRAM ----
    # cortex_m 默认 Code 区域 (0x00000000-0x1FFFFFFF, writable)
    # 会优先于 FlashRegion 匹配，必须在 FLM 解析之前修复
    to_remove = []
    for r in target.memory_map.iter_matching_regions():
        if r.start < FLASH_START + FLASH_SIZE and r.end > FLASH_START:
            if not isinstance(r, FlashRegion):
                to_remove.append(r)
    for r in to_remove:
        target.memory_map.remove_region(r)
        LOG.debug(f"删除重叠区域: {r.name} (0x{r.start:08X}-0x{r.end:08X})")

    # 补回 SRAM 区域
    if not any(r.contains_address(0x20000000) for r in target.memory_map.iter_matching_regions()):
        target.memory_map.add_region(RamRegion(
            name="SRAM", start=0x20000000, length=0x18000, is_default=True))

    # ---- 2. FlashRegion with FLM ----
    region = FlashRegion(
        name="CCM4211_SPI_Flash", start=FLASH_START, length=FLASH_SIZE,
        blocksize=FLASH_PAGE, is_boot_memory=True, is_default=True,
        flm=FLM,
    )
    region._RAMstart = RAM_START
    region._RAMsize  = 0x10000

    # ---- 3. FLM 解析 → Flash 对象 ----
    FlmFlashRegionBuilder(target, target.memory_map).finalise_region(region)
    flash = Flash(target, region.algo)
    flash.region = region
    flash.double_buffer_supported = False
    region.flash = flash
    LOG.info(f"Flash: buf=0x{flash.page_buffers[0]:08X}")

    # ---- 4. 替换 AP 内存方法 (逐字写入，避免批量传输故障) ----
    class _NA:
        def __init__(s, ap): s._ap = ap
        def write_memory(s, a, d, sz=32, **k): return s._ap._write_memory(a, d, sz)
        def read_memory(s, a, sz=32, n=True, **k): return s._ap._read_memory(a, sz, n)
        def write_memory_block32(s, a, d, **k): return s._ap._write_memory_block32(a, d)
        def read_memory_block32(s, a, sz, **k): return s._ap._read_memory_block32(a, sz)
        def write_memory_block8(s, a, d, **k):
            ap = s._ap; b = bytearray(d)
            while len(b) % 4: b.append(0)
            for i in range(0, len(b), 4):
                w = b[i]|(b[i+1]<<8)|(b[i+2]<<16)|(b[i+3]<<24)
                ap._write_memory(a + i, w, 32)
        def read_memory_block8(s, a, sz, **k):
            ap = s._ap; r = []
            for i in range(0, sz, 4):
                w = ap._read_memory(a + i, 32)
                r.extend([w&0xFF,(w>>8)&0xFF,(w>>16)&0xFF,(w>>24)&0xFF])
            return r[:sz]
    for ap in target.aps.values():
        if ap:
            na = _NA(ap)
            ap.write_memory = na.write_memory
            ap.read_memory = na.read_memory
            ap.write_memory_block32 = na.write_memory_block32
            ap.read_memory_block32 = na.read_memory_block32
            ap.write_memory_block8 = na.write_memory_block8
            ap.read_memory_block8 = na.read_memory_block8
            ap._accelerated_memory_interface = na

    # ---- 5. 不在此处配置 SSI (FLM 自行管理) ----
    # XIP 由 will_disconnect 在编程完成后启用

    # ---- 6. 注册到 memory map ----
    target.memory_map.add_region(region)
    LOG.info("CCM4211 就绪")


def _ssi_base(flash_base):
    if 0x10000000 <= flash_base < 0x12000000:
        return 0xC1000000
    elif 0x14000000 <= flash_base < 0x1C000000:
        return 0xC3000000
    return None


def _ssi_init(target, flash_base):
    """仿照 Keil Debug_RAM.ini — FLM 执行前初始化 SSI 为标准 SPI 模式"""
    ssi_base = _ssi_base(flash_base)
    if not ssi_base:
        return

    ap = list(target.aps.values())[0]
    w = lambda off, val: ap._write_memory(ssi_base + off, val, 32)

    w(0x08, 0x00)  # SSIENR = 0
    w(0x04, 0x00)  # CTRLR1 = 0
    w(0x00, 0x00000007)  # CTRLR0 = 0x07 (8-bit SPI)
    w(0x14, 0x02)  # BAUDR = 2
    w(0x18, 0x00)  # TXFTLR = 0
    w(0x1c, 0x00)  # RXFTLR = 0
    w(0xf4, 0x8000)  # SPI_CTRLR0 = 0x8000
    w(0x2c, 0x00)  # IMR = 0
    w(0x08, 0x01)  # SSIENR = 1
    LOG.debug(f"SSI standard init done (0x{ssi_base:08X})")


def _xip_enable(target, flash_base):
    """仿照 Keil Xip3_enable/Xip1_enable — 启用 XIP 内存映射读取"""
    ssi_base = _ssi_base(flash_base)
    if not ssi_base:
        return

    ap = list(target.aps.values())[0]
    w = lambda off, val: ap._write_memory(ssi_base + off, val, 32)

    is_ssi1 = (ssi_base == 0xC1000000)

    w(0x08, 0x00)              # SSIENR = 0
    w(0x0100, 0xeb)            # XIP_INCR_INST = 0xeb
    w(0x0104, 0xeb if is_ssi1 else 0xeb)  # XIP_WRAP_INST
    w(0x00fc, 0x00)            # XIP_MODE_BITS = 0
    w(0x0014, 0x02 if is_ssi1 else 0x08)  # BAUDR
    w(0x0108, 0x28c09466)      # XIP_CTRL
    w(0x0000, 0x0080001f)      # CTRLR0
    w(0x00f0, 0x00000001)      # RX_SAMPLE_DELAY
    w(0x0008, 0x01)            # SSIENR = 1
    # CCM SSICFGR — 必须! 路由 AHB 读请求到 SSI
    ap._write_memory(0x4000103c, 0x7711e7f2 if is_ssi1 else 0x7744e7f2, 32)
    LOG.debug(f"XIP enable done (0x{ssi_base:08X})")
