"""
CCM4211 自定义 pyOCD Target — 不做 DPIDR 严格匹配，集成 FLM 算法
用法: python3 flash_ccm4211.py <firmware>
"""
import os, logging
from pyocd.coresight.coresight_target import CoreSightTarget
from pyocd.core.memory_map import FlashRegion, RamRegion, MemoryMap, MemoryType

LOG = logging.getLogger(__name__)

FLM_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "ccm4211_spi_flash6_16M.FLM")

FLASH_START = 0x14000000

# 根据 flash 地址自动选择 SSI 基地址
def _get_ssi_base(flash_start):
    if 0x10000000 <= flash_start < 0x12000000:
        return 0xC1000000  # SSI1
    elif 0x14000000 <= flash_start < 0x1C000000:
        return 0xC3000000  # SSI3
    return None
FLASH_SIZE  = 0x01000000
FLASH_PAGE  = 0x1000
RAM_START   = 0x20000000
RAM_SIZE    = 0x17000


class CCM4211(CoreSightTarget):
    VENDOR = "ATS_Chip"
    PART_NUMBER = "CCM4211"
    PART_FAMILIES = ["CCM4211"]

    @staticmethod
    def _default_memory_map():
        mem_map = MemoryMap()
        mem_map.add_region(FlashRegion(
            name="CCM4211_SPI_Flash",
            start=FLASH_START, length=FLASH_SIZE, blocksize=FLASH_PAGE,
            is_boot_memory=True, is_default=True, is_testable=False,
            is_powered_on_boot=True, flm=FLM_PATH,
        ))
        mem_map.add_region(RamRegion(
            name="SRAM", start=0x20000000, length=0x18000, is_default=True,
        ))
        mem_map.add_region(RamRegion(
            name="PSRAM", start=0x1C000000, length=0x01000000,
        ))
        return mem_map

    def __init__(self, session, memory_map=None):
        super().__init__(session, memory_map or self._default_memory_map())

    def create_init_sequence(self):
        seq = super().create_init_sequence()
        # 1. create_flash 之前：强制 FLM 使用 SRAM
        seq.insert_before('create_flash',
            ('ccm4211_set_ram', self._set_flash_ram))
        # 2. create_flash 之后：禁双缓冲 + 禁加速写入
        seq.insert_after('create_flash',
            ('ccm4211_post_flash', self._post_flash_setup))
        return seq

    def _set_flash_ram(self):
        """强制 FLM 使用 SRAM（默认会选 PSRAM，擦除后 PSRAM 不可用）"""
        for region in self.memory_map.iter_matching_regions(type=MemoryType.FLASH):
            if isinstance(region, FlashRegion) and region.flm:
                region._RAMstart = RAM_START
                region._RAMsize = RAM_SIZE
                LOG.debug("CCM4211: FLM RAM = SRAM (0x%08X, %dKB)", RAM_START, RAM_SIZE // 1024)

    def _post_flash_setup(self):
        """禁用双缓冲（暂不替换加速接口，先验证基础流程）"""
        for region in self.memory_map.iter_matching_regions(type=MemoryType.FLASH):
            if isinstance(region, FlashRegion) and region.flash:
                region.flash.double_buffer_supported = False
                LOG.debug("CCM4211: 双缓冲已禁用")

    def _replace_accel_interface(self):
        class _NonAccel:
            def __init__(self, ap):
                self._ap = ap
            def write_memory(self, addr, data, transfer_size=32, **kw):
                return self._ap._write_memory(addr, data, transfer_size)
            def read_memory(self, addr, transfer_size=32, now=True, **kw):
                return self._ap._read_memory(addr, transfer_size, now)
            def write_memory_block32(self, addr, data, **kw):
                return self._ap._write_memory_block32(addr, data)
            def read_memory_block32(self, addr, size, **kw):
                return self._ap._read_memory_block32(addr, size)
            def write_memory_block8(self, addr, data, **kw):
                ap = self._ap; d = bytearray(data)
                while len(d) % 4: d.append(0)
                for i in range(0, len(d), 4):
                    w = d[i] | (d[i+1]<<8) | (d[i+2]<<16) | (d[i+3]<<24)
                    ap._write_memory(addr + i, w, 32)
            def read_memory_block8(self, addr, size, **kw):
                ap = self._ap; r = []
                for i in range(0, size, 4):
                    w = ap._read_memory(addr + i, 32)
                    r.extend([w&0xFF,(w>>8)&0xFF,(w>>16)&0xFF,(w>>24)&0xFF])
                return r[:size]

        for ap in self.aps.values():
            if ap is not None:
                ap._accelerated_memory_interface = _NonAccel(ap)
                ap._create_accelerated_memory_interface = lambda self: None
        LOG.debug("CCM4211: AHB-AP 加速写入已禁用（逐字模式）")


def register():
    import pyocd.target
    from pyocd.target.builtin import BUILTIN_TARGETS
    pyocd.target.TARGET['ccm4211'] = CCM4211
    pyocd.target.TARGET['CCM4211'] = CCM4211
    BUILTIN_TARGETS['ccm4211'] = CCM4211
    BUILTIN_TARGETS['CCM4211'] = CCM4211
