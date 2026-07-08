#!/usr/bin/env python3
"""
HTC Test Suite Runner

自动发现并运行 test_*.py 中的所有测试函数，汇总通过/失败计数。

用法:
    python3 run_tests.py                # 运行所有测试
    python3 run_tests.py --list         # 列出所有测试模块
    python3 run_tests.py test_parser    # 仅运行指定模块 (不含 .py)
"""

import sys
import os
import importlib
import traceback
from pathlib import Path


def discover_test_modules(test_dir: str) -> list[str]:
    """发现 test_*.py 模块名称（不含 .py 后缀）。"""
    modules = []
    for f in sorted(os.listdir(test_dir)):
        if f.startswith("test_") and f.endswith(".py") and f != "run_tests.py":
            modules.append(f[:-3])  # 去掉 .py
    return modules


def find_test_functions(module) -> list:
    """找到模块中的 test_ 开头且可调用的函数，按定义顺序返回。"""
    import inspect
    funcs = []
    for name, obj in inspect.getmembers(module, inspect.isfunction):
        if name.startswith("test_"):
            funcs.append((name, obj))
    # 按源代码行号排序
    try:
        source = inspect.getsource(module)
        lines = source.split("\n")
        def _line_of(func_name):
            for i, line in enumerate(lines):
                if f"def {func_name}(" in line:
                    return i
            return 9999
        funcs.sort(key=lambda x: _line_of(x[0]))
    except Exception:
        pass
    return funcs


def run_module_tests(module_name: str, test_dir: str) -> tuple[int, int, list[str]]:
    """运行一个模块中的所有测试，返回 (passed, failed, failure_details)。"""
    print(f"\n{'=' * 60}")
    print(f"Module: {module_name}")
    print(f"{'=' * 60}")

    try:
        # 将 test_dir 加入 sys.path 以便直接导入
        if test_dir not in sys.path:
            sys.path.insert(0, test_dir)
        module = importlib.import_module(module_name)
    except Exception as e:
        print(f"[ERROR] Failed to import {module_name}: {e}")
        return 0, 1, [f"{module_name}: import error: {e}"]

    test_funcs = find_test_functions(module)
    if not test_funcs:
        print(f"[WARN] No test_* functions found in {module_name}")
        return 0, 0, []

    passed = 0
    failed = 0
    failures = []

    # 重置模块的全局计数器（如果存在）
    for attr in ["_passed", "_failed"]:
        if hasattr(module, attr):
            setattr(module, attr, 0)

    for func_name, func in test_funcs:
        try:
            func()
        except Exception as e:
            detail = f"{module_name}.{func_name}: {e}"
            print(f"[FAIL] {func_name}: unexpected exception: {e}")
            traceback.print_exc()
            failed += 1
            failures.append(detail)

    # 读取模块的全局计数器
    if hasattr(module, "_passed") and hasattr(module, "_failed"):
        passed = module._passed
        failed = module._failed
    else:
        # 回退：根据输出计数
        passed = len(test_funcs) - failed

    print(f"\n{module_name}: {passed} passed, {failed} failed")
    return passed, failed, failures


def main() -> None:
    test_dir = os.path.dirname(os.path.abspath(__file__))
    os.chdir(test_dir)  # 确保工作目录正确

    # 解析命令行参数
    args = sys.argv[1:]
    if "--list" in args:
        modules = discover_test_modules(test_dir)
        print("Available test modules:")
        for m in modules:
            print(f"  {m}")
        return

    # 确定要运行的模块
    if args:
        target_modules = []
        for arg in args:
            # 支持 "test_parser" 或 "test_parser.py"
            name = arg.replace(".py", "")
            if name in discover_test_modules(test_dir):
                target_modules.append(name)
            else:
                print(f"[WARN] Module not found: {arg}")
        if not target_modules:
            print("No valid test modules specified.")
            sys.exit(1)
    else:
        target_modules = discover_test_modules(test_dir)

    if not target_modules:
        print("No test modules found.")
        sys.exit(1)

    # 确保 mkrtos_tool 可以被导入
    repo_root = os.path.dirname(os.path.dirname(test_dir))
    if repo_root not in sys.path:
        sys.path.insert(0, repo_root)

    total_passed = 0
    total_failed = 0
    all_failures: list[str] = []

    for module_name in target_modules:
        p, f, failures = run_module_tests(module_name, test_dir)
        total_passed += p
        total_failed += f
        all_failures.extend(failures)

    # 总结
    print(f"\n{'=' * 60}")
    print(f"Test Suite Summary")
    print(f"{'=' * 60}")
    print(f"Total: {total_passed + total_failed} tests")
    print(f"Passed: {total_passed}")
    print(f"Failed: {total_failed}")

    if all_failures:
        print(f"\nFailed tests:")
        for f in all_failures:
            print(f"  - {f}")

    print(f"{'=' * 60}")
    sys.exit(1 if total_failed > 0 else 0)


if __name__ == "__main__":
    main()
