#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Standalone HTC compiler entry point for mkrtos-lite.

Usage:
    python3 mkrtos_tool/htc_compile.py -i board.hts -o build/generated/mk_hardgen.h

This script wraps the HTC compiler pipeline without requiring the mr-library
Dock plugin system.
"""

import sys
import os
from argparse import ArgumentParser
from pathlib import Path

# Ensure the htc package is importable from its parent directory
_htc_dir = Path(__file__).parent / "htc"
_parent_dir = _htc_dir.parent
if str(_parent_dir) not in sys.path:
    sys.path.insert(0, str(_parent_dir))

from htc.compiler import CompileOptions, HTCCompiler


def main() -> int:
    parser = ArgumentParser(
        description="HTC - Hardware Tree Compiler for mkrtos-lite")
    parser.add_argument("-i", "--input", required=True,
                        help="Input .hts file path")
    parser.add_argument("-o", "--output",
                        default="build/generated/mk_hardgen.h",
                        help="Output header file path "
                             "(default: build/generated/mk_hardgen.h)")
    args = parser.parse_args()

    input_path = Path(args.input).resolve()
    output_path = Path(args.output).resolve()

    if not input_path.exists():
        print(f"Error: Input file not found: {input_path}", file=sys.stderr)
        return 1

    # Create output directory if needed
    output_path.parent.mkdir(parents=True, exist_ok=True)

    print(f"HTC: Compiling {input_path} -> {output_path}")

    compiler = HTCCompiler()
    options = CompileOptions(input_path=input_path, output_path=output_path)
    result = compiler.compile(options)

    # Print diagnostics (if any)
    diag_text = result.diagnostics.format_all()
    if diag_text:
        print(diag_text, file=sys.stderr)

    if not result.ok:
        print(f"\nHTC: Compilation failed", file=sys.stderr)
        return 1

    # Write output
    output_path.write_text(result.header_text, encoding="utf-8")
    print(f"HTC: Successfully wrote {output_path} "
          f"({len(result.header_text)} bytes)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
