#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_arch_parity.py —— arch 向下适配层四 ISA 齐平门禁（V0.6 / W2，验收 V6-3）

V6-3 的测量方式写的是「编译 + 头文件比对」。编译那一半要 riscv 工具链（V0.6 构建矩阵没有），
比对那一半以前只能靠人眼对四个目录 —— 人眼会漏，漏了也没人知道。这个脚本把比对做成门禁。

检查 3 条，任一违反即退出码 1：
  1. 五个 ISA 目录都在：cortex-m4 / cortex-m33 / riscv / posix / xtensa
  2. 每个目录都有四个头：arch_atomic.h / arch_bits.h / arch_cpup.h / arch_irq.h
  3. 四个目录导出的 `static inline` 符号集合**完全一致**（多一个、少一个都报）

为什么是"完全一致"而不是"至少有"：
  V6-3 的语义是"4 个 ISA 导出同一组符号"。某个 ISA 多出一个私有 helper，
  上层一旦用了它，换架构就编不过 —— 那正是这条要提前抓住的。

为什么按符号名集合比、不按出现次数：
  arch_irq.h 这类头会写 `#if defined(__arm__) … #else 占位 … #endif` 两个分支，
  同一个函数名出现两次是**故意的**（真实现 + 占位，让头文件能被任意编译器解析）。
  次数不同不代表能力不同，符号名是否齐才代表。

用法：
  python tools/check_arch_parity.py            # 门禁
  python tools/check_arch_parity.py --json     # 输出 JSON（供 CI 解析）
  python tools/check_arch_parity.py -v         # 同时打印每个 ISA 的符号数
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
ARCH_DIR = ROOT / "kernel" / "arch"

ISAS = ["cortex-m4", "cortex-m33", "riscv", "posix", "xtensa"]
REQUIRED_HEADERS = ["arch_atomic.h", "arch_bits.h", "arch_cpup.h", "arch_irq.h"]

# 只认 `static inline <type...> arch_xxx(` 的定义；多行签名也能命中
INLINE_RE = re.compile(r"static\s+inline\s+[A-Za-z_][\w\s\*]*?\b(arch_\w+)\s*\(")


def collect(isa: str) -> tuple[set[str], list[str]]:
    """返回 (该 ISA 导出的符号集合, 违规列表)。"""
    d = ARCH_DIR / isa / "include"
    problems: list[str] = []
    syms: set[str] = set()

    if not d.is_dir():
        problems.append(f"缺目录 kernel/arch/{isa}/include")
        return syms, problems

    for h in REQUIRED_HEADERS:
        if not (d / h).is_file():
            problems.append(f"kernel/arch/{isa}/include 缺 {h}")

    for f in sorted(d.glob("arch_*.h")):
        for m in INLINE_RE.finditer(f.read_text(encoding="utf-8")):
            syms.add(m.group(1))

    if not syms:
        problems.append(f"kernel/arch/{isa} 没扫到任何 arch_* 符号（头文件格式变了？）")
    return syms, problems


def main() -> int:
    ap = argparse.ArgumentParser(description="arch 四 ISA 齐平门禁")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    ap.add_argument("-v", "--verbose", action="store_true", help="打印每个 ISA 的符号数")
    args = ap.parse_args()

    violations: list[str] = []
    table: dict[str, set[str]] = {}

    for isa in ISAS:
        syms, problems = collect(isa)
        table[isa] = syms
        violations.extend(problems)

    present = [isa for isa in ISAS if table[isa]]
    if len(present) >= 2:
        expected = set().union(*(table[isa] for isa in present))
        for isa in present:
            for name in sorted(expected - table[isa]):
                violations.append(f"{isa} 缺符号 {name}（其余 ISA 有 → 换架构会编不过）")

    if args.json:
        print(json.dumps({
            "isas": {isa: sorted(table[isa]) for isa in ISAS},
            "counts": {isa: len(table[isa]) for isa in ISAS},
            "violations": violations,
        }, ensure_ascii=False, indent=2))
        return 1 if violations else 0

    if args.verbose:
        for isa in ISAS:
            print(f"[arch] {isa:12s} {len(table[isa]):2d} 个符号")

    if violations:
        for v in violations:
            print(f"[check_arch] 违规：{v}")
        print(f"[check_arch] {len(violations)} 处违规")
        return 1

    n = len(set().union(*table.values()))
    print(f"[check_arch] {len(ISAS)} 个 ISA 符号齐平（{n} 个）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
