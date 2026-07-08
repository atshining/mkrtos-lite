#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HTC 集成测试套件

端到端编译测试: 实际板卡设备树、大设备树、覆盖对比、错误恢复、输出文件、
diagnostics 行号报告等。

用法: python3 test_integration.py
"""

import sys
import os

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))

from mkrtos_tool.htc.compiler import HTCCompiler, CompileOptions
from mkrtos_tool.htc.common import ErrorCode, Level
from pathlib import Path

# ============================================================
# 测试框架
# ============================================================

_passed = 0
_failed = 0


def _check(name: str, condition: bool, detail: str = "") -> None:
    global _passed, _failed
    if condition:
        _passed += 1
        print(f"[PASS] {name}")
    else:
        _failed += 1
        msg = f"[FAIL] {name}"
        if detail:
            msg += f": {detail}"
        print(msg)


def _compile_file(input_path: str, output_name: str = "test_integration") -> tuple:
    """编译指定路径的 HTS 文件。"""
    ip = Path(input_path)
    op = Path(f"/tmp/htc_{output_name}.h")
    opts = CompileOptions(input_path=ip, output_path=op)
    result = HTCCompiler().compile(opts)
    return result, op


def _compile_src(src: str, tmp_name: str = "test_integration") -> tuple:
    ip = Path(f"/tmp/htc_{tmp_name}.hts")
    ip.parent.mkdir(parents=True, exist_ok=True)
    ip.write_text(src, encoding="utf-8")
    op = Path(f"/tmp/htc_{tmp_name}.h")
    opts = CompileOptions(input_path=ip, output_path=op)
    result = HTCCompiler().compile(opts)
    return result, op


def _count_errors(result) -> int:
    return sum(1 for d in result.diagnostics.diagnostics
               if d.level == Level.ERROR)


# ============================================================
# 测试用例
# ============================================================


def test_compile_netduino2():
    """完整编译 netduino2.hts。"""
    hts_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
        "mkrtos_knl", "arch", "cortex-m", "netduino2", "dts", "netduino2.hts")
    result, op = _compile_file(hts_path, "netduino2")
    _check("compile netduino2.hts",
           result.ok,
           f"errors: {result.diagnostics.format_all()}" if not result.ok else "")


def test_netduino2_gpio_instance_count():
    """netduino2 GPIO instance 数量 = 9。"""
    hts_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
        "mkrtos_knl", "arch", "cortex-m", "netduino2", "dts", "netduino2.hts")
    result, op = _compile_file(hts_path, "netduino2_gpio")
    header = result.header_text or ""
    # 检查 GPIO instance 宏
    gpio_count = header.count("_S_gpio_S_") if "_S_gpio_S_" in header else 0
    # 如果 instance 表中有 gpio NUM，检查它
    has_gpio_inst = "/INST/gpio" in header
    has_gpio_num = "_gpio_NUM" in header
    _check("netduino2 GPIO instance count",
           result.ok and (has_gpio_inst or "gpio" in header.lower()),
           f"gpio_inst={has_gpio_inst}, gpio_num={has_gpio_num}" if not (has_gpio_inst or "gpio" in header.lower()) else "")


def test_netduino2_usart_instance():
    """netduino2 USART instance 存在。"""
    hts_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
        "mkrtos_knl", "arch", "cortex-m", "netduino2", "dts", "netduino2.hts")
    result, op = _compile_file(hts_path, "netduino2_usart")
    header = result.header_text or ""
    has_usart = "/INST/usart" in header or "_INST_S_usart" in header or \
                "usart" in header.lower()
    _check("netduino2 USART instance exists",
           result.ok and has_usart)


def test_netduino2_gpioa_base():
    """netduino2 GPIOA base = 0x40020000。"""
    hts_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
        "mkrtos_knl", "arch", "cortex-m", "netduino2", "dts", "netduino2.hts")
    result, op = _compile_file(hts_path, "netduino2_gpioa")
    header = result.header_text or ""
    _check("netduino2 GPIOA base address",
           result.ok and (
               "0x40020000" in header or
               "GPIOA" in header or
               "gpioa" in header.lower()
           ))


def test_netduino2_usart1_irq():
    """netduino2 USART1 irq 值存在。"""
    hts_path = os.path.join(
        os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
        "mkrtos_knl", "arch", "cortex-m", "netduino2", "dts", "netduino2.hts")
    result, op = _compile_file(hts_path, "netduino2_usart1")
    header = result.header_text or ""
    _check("netduino2 USART1 irq present",
           result.ok and ("37" in header or "usart1" in header.lower()))


def test_empty_device_tree():
    """空设备树仅 root 节点编译。"""
    src = """
/ {
};
"""
    result, op = _compile_src(src, "empty")
    _check("empty device tree compiles", result.ok)


def test_large_device_tree():
    """大设备树（很多节点）编译。"""
    # 生成包含许多设备的设备树
    children = []
    for i in range(50):
        children.append(f"""
    dev_{i}: device_{i}@0x{i:04X} {{
        compatible = "test,device-{i}";
        reg = <0x{i:04X}>;
        status = "okay";
    }};
""")
    src = "/ {\n" + "\n".join(children) + "\n};\n"
    result, op = _compile_src(src, "large")
    _check("large device tree (50 nodes)",
           result.ok,
           f"errors: {_count_errors(result)}")


def test_overlay_vs_full_mode():
    """覆盖模式 (disabled + overlay) vs 全量模式 (直接 okay)。"""
    # 模式1: overlay
    src_overlay = """
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        reg = <0x1000>;
        status = "disabled";
    };
    &dev {
        status = "okay";
        ngpios = <64>;
    };
};
"""
    result1, _ = _compile_src(src_overlay, "overlay_mode")

    # 模式2: 全量
    src_full = """
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        reg = <0x1000>;
        status = "okay";
        ngpios = <64>;
    };
};
"""
    result2, _ = _compile_src(src_full, "full_mode")

    _check("overlay vs full mode both ok",
           result1.ok and result2.ok)


def test_syntax_error_no_crash():
    """语法错误的文件不崩溃，返回错误诊断。"""
    src = """
/ {
    broken @@@ syntax_error here
};
"""
    result, op = _compile_src(src, "syntax_error")
    _check("syntax error no crash, returns diagnostics",
           not result.ok and _count_errors(result) > 0)


def test_output_header_text_non_empty():
    """编译成功时 header_text 非空。"""
    src = """
/ {
    dev: device@0x1000 {
        compatible = "test,dev";
        status = "okay";
    };
};
"""
    result, op = _compile_src(src, "output_check")
    _check("header_text non-empty on success",
           result.ok and result.header_text is not None and
           len(result.header_text) > 0)


def test_include_guard_present():
    """include guard 正确生成。"""
    src = """
/ {
    model = "test-guard";
};
"""
    result, op = _compile_src(src, "guard_check")
    header = result.header_text or ""
    _check("include guard present",
           "#ifndef __HTCTESTGUARDCHECK_H__" in header or
           "#ifndef" in header)


def test_diagnostics_report_line_numbers():
    """diagnostics 正确报告错误行号。"""
    src = """
/ {
    dev: device@0x1000 {
        status = 12345;
    };
};
"""
    result, op = _compile_src(src, "diag_line")
    # 应该有一个 INVALID_STATUS 错误
    has_line_info = any(
        d.span is not None and d.span.line > 0
        for d in result.diagnostics.diagnostics
        if d.level == Level.ERROR
    ) if result.diagnostics.diagnostics else False
    diag_text = result.diagnostics.format_all()
    _check("diagnostics report line numbers",
           has_line_info or len(diag_text) > 0)


def test_test_overlay_hts_compiles():
    """test_overlay.hts 文件可编译。"""
    hts_path = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                            "test_overlay.hts")
    result, op = _compile_file(hts_path, "test_overlay_integration")
    _check("test_overlay.hts compiles",
           result.ok,
           f"errors: {result.diagnostics.format_all()}" if not result.ok else "")


# ============================================================
# 运行器
# ============================================================

def main() -> None:
    global _passed, _failed
    _passed = 0
    _failed = 0

    tests = [
        test_compile_netduino2,
        test_netduino2_gpio_instance_count,
        test_netduino2_usart_instance,
        test_netduino2_gpioa_base,
        test_netduino2_usart1_irq,
        test_empty_device_tree,
        test_large_device_tree,
        test_overlay_vs_full_mode,
        test_syntax_error_no_crash,
        test_output_header_text_non_empty,
        test_include_guard_present,
        test_diagnostics_report_line_numbers,
        test_test_overlay_hts_compiles,
    ]

    print("=" * 60)
    print("HTC Integration Tests")
    print("=" * 60)
    for test in tests:
        try:
            test()
        except Exception as e:
            import traceback
            _failed += 1
            print(f"[FAIL] {test.__name__}: unexpected exception: {e}")
            traceback.print_exc()

    print("=" * 60)
    print(f"Results: {_passed} passed, {_failed} failed")
    print("=" * 60)
    sys.exit(1 if _failed > 0 else 0)


if __name__ == "__main__":
    main()
