#!/usr/bin/env python3
"""
CCM4211 SPI Flash 手动烧录工具
完全绕过 pyOCD FlashBuilder，直接控制 FLM 算法调用

用法:
  python3 mkrtos_script/ccm4211/flash_manual.py build/output/mkrtos.elf
  python3 mkrtos_script/ccm4211/flash_manual.py build/mkrtos_boot/bootstrap.bin 0x14002000
"""
import os, sys, struct, time, logging

logging.basicConfig(level=logging.INFO, format="%(message)s")
LOG = logging.getLogger(__name__)

FLM_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "ccm4211_spi_flash6_16M.FLM")

FLASH_BASE = 0x14000000
FLASH_SIZE = 0x01000000
SECTOR_SIZE = 0x1000

STLINK_ID = "63004500050000543931574E"


def connect():
    from pyocd.core.helpers import ConnectHelper
    session = ConnectHelper.session_with_chosen_probe(
        unique_id=STLINK_ID,
        target_override='cortex_m',
        connect_mode='halt',       # halt 模式让 boot ROM 先初始化时钟/外设
        frequency=200000,
    )
    # 手动 open session（with 语句会 close）
    session.open()
    board = session.board
    target = board.target

    # 禁用加速写入 — CCM4211 不支持 ST-Link 批量传输
    # 用伪加速接口替代，通过逐字 _write_memory/_read_memory 实现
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
            ap = self._ap
            d = bytearray(data)
            while len(d) % 4:
                d.append(0)
            for i in range(0, len(d), 4):
                w = d[i] | (d[i+1]<<8) | (d[i+2]<<16) | (d[i+3]<<24)
                ap._write_memory(addr + i, w, 32)
        def read_memory_block8(self, addr, size, **kw):
            ap = self._ap
            r = []
            for i in range(0, size, 4):
                w = ap._read_memory(addr + i, 32)
                r.extend([w & 0xFF, (w>>8) & 0xFF, (w>>16) & 0xFF, (w>>24) & 0xFF])
            return r[:size]

    for ap in target.aps.values():
        if ap is not None:
            ap._accelerated_memory_interface = _NonAccel(ap)
            ap._create_accelerated_memory_interface = lambda self: None

    LOG.info(f"已连接: Cortex-M7")

    return session, target


def load_flm(target):
    """加载并解析 FLM 算法"""
    from pyocd.target.pack.flash_algo import PackFlashAlgo

    pack_algo = PackFlashAlgo(FLM_PATH)
    page_size = pack_algo.page_size
    LOG.info(f"FLM: page={page_size}B  sector={SECTOR_SIZE}B")

    # 构建 algo dict（使用 SRAM，不用 PSRAM）
    from pyocd.core.memory_map import RamRegion
    ram_for_algo = RamRegion(start=0x20000000, length=0x10000, name="SRAM_ALGO")

    algo = pack_algo.get_pyocd_flash_algo(page_size, ram_for_algo)
    LOG.info(f"algo: load=0x{algo['load_address']:08X}  "
             f"buf=0x{algo['page_buffers'][0]:08X}  "
             f"stack=0x{algo['begin_stack']:08X}  "
             f"static_base=0x{algo['static_base']:08X}  "
             f"instructions={len(algo['instructions'])*4}B")
    LOG.info(f"  pc_init=0x{algo['pc_init']:08X}  "
             f"pc_erase_sector=0x{algo['pc_erase_sector']:08X}  "
             f"pc_program_page=0x{algo['pc_program_page']:08X}")

    return pack_algo, algo


def write_words(target, addr, words):
    """逐字写入（非加速），每字都通过 _write_memory"""
    ap = list(target.aps.values())[0]
    for i, w in enumerate(words):
        ap._write_memory(addr + i * 4, w, 32)


def read_words(target, addr, count):
    """逐字读取"""
    ap = list(target.aps.values())[0]
    return [ap._read_memory(addr + i * 4, 32) for i in range(count)]


def call_flm(target, algo, pc, r0=0, r1=0, r2=0, r3=0, timeout=30.0):
    """调用 FLM 函数并等待完成"""
    end_addr = algo['load_address'] + len(algo['instructions']) * 4

    # 设置断点在 FLM 返回地址
    target.set_breakpoint(end_addr)

    # 写参数到寄存器
    target.write_core_register('r0', r0)
    target.write_core_register('r1', r1)
    target.write_core_register('r2', r2)
    target.write_core_register('r3', r3)
    target.write_core_register('r9', algo['static_base'])
    target.write_core_register('sp', algo['begin_stack'])
    target.write_core_register('lr', end_addr | 1)  # thumb mode
    target.write_core_register('pc', pc)

    # 恢复运行并等待断点
    target.resume()
    start = time.time()
    while target.get_state() == target.State.RUNNING:
        if time.time() - start > timeout:
            LOG.error(f"FLM 超时 (>{timeout}s)")
            target.halt()
            target.remove_breakpoint(end_addr)
            return -1
        time.sleep(0.01)

    # 读返回值
    result = target.read_core_register('r0')
    target.remove_breakpoint(end_addr)
    return result


def flash_init(target, algo):
    """初始化 FLM — 先加载代码到 RAM，再调用 Init"""
    LOG.info("加载 FLM 代码到 RAM...")
    load_addr = algo['load_address']
    instructions = algo['instructions']

    # 逐字写入 FLM 代码
    write_words(target, load_addr, instructions)

    # 验证前几个字
    verify = read_words(target, load_addr, min(8, len(instructions)))
    match = all(v == instructions[i] for i, v in enumerate(verify))
    LOG.info(f"  加载{'成功' if match else '失败!'} (前{len(verify)}字验证)")

    if not match:
        LOG.error(f"  期望: {[hex(x) for x in instructions[:4]]}")
        LOG.error(f"  实际: {[hex(x) for x in verify]}")
        return -1

    # 先测试断点机制: 在 load_addr 放一条 "MOV R0, #0; BX LR" 指令
    # 编码: 0x2000 (MOVS R0, #0) + 0x4770 (BX LR) = 0x47702000
    LOG.info("测试断点机制...")
    nop_func = 0x47702000  # MOV R0, #0; BX LR
    write_words(target, load_addr, [nop_func])
    end_addr = load_addr + 4
    target.set_breakpoint(end_addr)
    target.write_core_register('lr', end_addr | 1)
    target.write_core_register('pc', load_addr | 1)
    target.write_core_register('sp', algo['begin_stack'])
    target.resume()
    time.sleep(0.1)
    state = target.get_state()
    if state != target.State.RUNNING:
        r0 = target.read_core_register('r0')
        LOG.info(f"  断点测试 OK: R0={r0} (应为0)")
        target.remove_breakpoint(end_addr)
    else:
        target.halt()
        LOG.error(f"  断点测试失败: CPU 仍在运行")
        target.remove_breakpoint(end_addr)
        return -1

    # 重新写回 FLM 代码
    write_words(target, load_addr, instructions)

    LOG.info("FLM Init...")
    r = call_flm(target, algo, algo['pc_init'],
                 FLASH_BASE, 0, 3)  # adr, clk=0 (不改变时钟), fnc=3
    if r != 0:
        LOG.warning(f"Init 返回 {r}")
    else:
        LOG.info("Init OK")
    return r


def flash_uninit(target, algo):
    """反初始化 FLM"""
    r = call_flm(target, algo, algo['pc_uninit'], 1)
    return r


def flash_erase_chip(target, algo):
    """全片擦除"""
    LOG.info("全片擦除 (16MB)...")
    r = call_flm(target, algo, algo['pc_erase_chip'], timeout=120.0)
    if r != 0:
        raise RuntimeError(f"EraseChip 失败: {r}")
    LOG.info("擦除完成")


def flash_erase_sector(target, algo, addr):
    """扇区擦除"""
    r = call_flm(target, algo, algo['pc_erase_sector'], addr)
    if r != 0:
        raise RuntimeError(f"EraseSector(0x{addr:08X}) 失败: {r}")
    return r


def flash_program_page(target, algo, flash_addr, data):
    """编程一页 — 先把数据逐字写入 RAM buffer，再调用 ProgramPage"""
    buf_addr = algo['page_buffers'][0]

    # 数据对齐到 4 字节
    d = bytearray(data)
    while len(d) % 4 != 0:
        d.append(0xFF)  # padding with 0xFF

    words = []
    for i in range(0, len(d), 4):
        words.append(d[i] | (d[i+1] << 8) | (d[i+2] << 16) | (d[i+3] << 24))

    # 逐字写入 RAM buffer
    write_words(target, buf_addr, words)

    # 调用 ProgramPage(flash_addr, size, buf_addr)
    r = call_flm(target, algo, algo['pc_program_page'],
                 flash_addr, len(data), buf_addr)
    if r != 0:
        raise RuntimeError(f"ProgramPage(0x{flash_addr:08X}, {len(data)}B) 失败: {r}")


def program_flash(target, algo, base_addr, data):
    """将数据烧录到 Flash"""
    total = len(data)
    offset = 0
    page_size = algo['page_buffers'][1] - algo['page_buffers'][0]  # 实际的 buffer size

    # 实际页大小从 FLM 获取
    actual_page = SECTOR_SIZE  # 使用 sector 大小作为页大小比较安全

    flash_init(target, algo)

    while offset < total:
        chunk = data[offset:offset + actual_page]
        flash_addr = base_addr + offset

        # 擦除
        flash_erase_sector(target, algo, flash_addr)

        # 编程
        flash_program_page(target, algo, flash_addr, chunk)

        offset += len(chunk)
        LOG.info(f"  进度: {offset}/{total} ({100*offset//total}%)")

    flash_uninit(target, algo)


def load_elf(target, path):
    """从 ELF 文件提取段数据"""
    from elftools.elf.elffile import ELFFile
    elf = ELFFile(open(path, 'rb'))
    segments = []
    for seg in elf.iter_segments():
        if seg.header.p_type == 'PT_LOAD' and seg.header.p_filesz > 0:
            vaddr = seg.header.p_vaddr
            data = seg.data()
            # 只取在 Flash 范围内的
            if FLASH_BASE <= vaddr < FLASH_BASE + FLASH_SIZE:
                segments.append((vaddr, data))
                LOG.info(f"  ELF 段: VMA=0x{vaddr:08X}  size={len(data)}")
    return segments


def main():
    if len(sys.argv) < 2:
        print(f"用法: {sys.argv[0]} <firmware.elf>")
        print(f"      {sys.argv[0]} <firmware.bin> <base_addr>")
        sys.exit(1)

    path = sys.argv[1]

    # 连接
    session, target = connect()
    try:
        # 加载 FLM
        pack_algo, algo = load_flm(target)

        # 准备数据
        operations = []
        if path.endswith('.elf'):
            operations = load_elf(target, path)
        elif path.endswith('.bin'):
            base = int(sys.argv[2], 0) if len(sys.argv) > 2 else FLASH_BASE
            with open(path, 'rb') as f:
                data = f.read()
            operations = [(base, data)]
        else:
            LOG.error("不支持的文件格式")
            sys.exit(1)

        if not operations:
            LOG.error("没有需要烧录的数据（是否地址在 Flash 范围外？）")
            sys.exit(1)

        # 烧录
        flash_init(target, algo)

        for vaddr, data in operations:
            LOG.info(f"烧录 0x{vaddr:08X} ({len(data)} bytes)...")
            offset = 0
            while offset < len(data):
                chunk_end = min(offset + SECTOR_SIZE, len(data))
                chunk = data[offset:chunk_end]
                addr = vaddr + offset

                flash_erase_sector(target, algo, addr)
                flash_program_page(target, algo, addr, chunk)

                offset = chunk_end
                pct = 100 * sum(op_len / len(data) for _, op_len in operations)
                LOG.info(f"  进度: {offset}/{len(data)} ({100*offset//len(data)}%)")

        flash_uninit(target, algo)
        LOG.info("烧录完成!")

        # 验证
        LOG.info("验证...")
        for vaddr, data in operations:
            actual = target.read_memory_block8(vaddr, min(64, len(data)))
            expected = data[:64]
            if bytes(actual[:len(expected)]) == expected:
                LOG.info(f"  0x{vaddr:08X}: OK")
            else:
                LOG.error(f"  0x{vaddr:08X}: MISMATCH")

    finally:
        session.close()


if __name__ == '__main__':
    main()
