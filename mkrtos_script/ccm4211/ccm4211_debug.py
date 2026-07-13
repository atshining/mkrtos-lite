# ccm4211_debug.py — VC_CORERESET + FPB 断点 + 内存映射修复
import logging, time
LOG = logging.getLogger(__name__)
DEMCR, VC = 0xE000EDFC, 1
RESET_HANDLER = 0x140013D4
FLASH_START = 0x14000000

def will_connect(board):
    """修复内存映射: Flash 标记为只读 → GDB 自动用硬断点"""
    target = board.target
    from pyocd.core.memory_map import FlashRegion
    to_remove = []
    for r in target.memory_map.iter_matching_regions():
        if r.start < 0x20000000 and r.end > FLASH_START:
            if not isinstance(r, FlashRegion):
                to_remove.append(r)
    for r in to_remove:
        target.memory_map.remove_region(r)
    target.memory_map.add_region(FlashRegion(
        name="Flash", start=FLASH_START, length=0x01000000,
        blocksize=0x1000, is_boot_memory=True, is_default=True))
    LOG.debug("Memory map: Flash(ro)")

def did_connect(board):
    target = board.target
    ap = list(target.aps.values())[0]

    ap._write_memory(DEMCR, VC, 32)
    target.reset_and_halt()
    LOG.info("VC_CORERESET: CPU @ boot ROM")

    target.set_breakpoint(RESET_HANDLER)
    ap._write_memory(DEMCR, 0, 32)
    target.resume()
    LOG.info("boot ROM 执行中...")

    for _ in range(200):
        if target.get_state() == target.State.HALTED:
            LOG.info("断点触发 @ Reset_Handler"); break
        time.sleep(0.01)
    else:
        target.halt()

    target.remove_breakpoint(RESET_HANDLER)
    LOG.info("就绪 (VC_CORERESET + Flash ro)")

def will_disconnect(target, resume=True): pass
def did_disconnect(target, resume=True): pass
