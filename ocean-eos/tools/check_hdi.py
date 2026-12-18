#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_hdi.py —— HDI 一致性门禁（V0.6 / W3，验收 V6-5）

检查 4 条，任何一条违反即退出码 1：
  1. 错误码集中：HDF_E_* / HDF_OK 只能在 hdi/include/hdf_types.h 里 #define，
     禁止各 *_if.h 局部定义（W3 收口标准：统一到一张表）。
  2. 契约标注：每个定义 *_ops_t 的 *_if.h 都必须带 @kind / @isr / @life 标注。
  3. ABI 成对：version.h 里每个 HDF_IFACE_* 都有同名 HDF_ABI_*，反之亦然。
  4. 器件级无 hw：HDI 的 *_ops_t 函数指针不得出现 void *hw（那是 PAL/LL 层的参数）。

用法：
  python tools/check_hdi.py            # 扫描全仓
  python tools/check_hdi.py --json     # 输出 JSON（供 CI 解析）
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HDI_DIR = ROOT / "driver" / "hdi" / "include"

OPS_RE = re.compile(r"typedef\s+struct\s*\{(.*?)\}\s*(\w+_ops_t)\s*;", re.S)
ANNOT_RE = re.compile(r"@kind\s+(\w+).*?@isr\s+(\S+).*?@life", re.S)
HW_IN_OPS_RE = re.compile(r"\(\s*[^)]*\bvoid\s*\*\s*\w+\s*[,)]")  # 函数指针参数里出现 void *x


def find_sources():
    return sorted(HDI_DIR.glob("*.h"))


def check_error_codes(violations):
    pat = re.compile(r"^\s*#\s*define\s+(HDF_OK|HDF_E_\w+)\b")
    for f in find_sources():
        if f.name == "hdf_types.h":
            continue
        for i, line in enumerate(f.read_text(encoding="utf-8").splitlines(), 1):
            if pat.match(line):
                violations.append(f"{f.name}:{i}: 局部定义错误码 '{line.strip()}'（应收进 hdf_types.h）")


def check_annotations(violations):
    for f in find_sources():
        text = f.read_text(encoding="utf-8")
        for m in OPS_RE.finditer(text):
            name = m.group(2)
            # 标注放在 typedef 前的注释里：取 typedef 之前的文本片段
            before = text[: m.start()]
            window = before[-400:]
            if not ANNOT_RE.search(window):
                violations.append(f"{f.name}: {name} 缺 @kind/@isr/@life 标注")


def check_abi_pairs(violations):
    vh = HDI_DIR / "version.h"
    if not vh.exists():
        violations.append("version.h 不存在")
        return
    text = vh.read_text(encoding="utf-8")
    ifaces = set(re.findall(r"#define\s+HDF_IFACE_(\w+)\s+", text))
    abis = set(re.findall(r"#define\s+HDF_ABI_(\w+)\s+", text))
    for name in sorted(ifaces - abis):
        violations.append(f"version.h: HDF_IFACE_{name} 无对应 HDF_ABI_{name}")
    for name in sorted(abis - ifaces):
        violations.append(f"version.h: HDF_ABI_{name} 无对应 HDF_IFACE_{name}")


def check_no_hw_in_ops(violations):
    for f in find_sources():
        text = f.read_text(encoding="utf-8")
        for m in OPS_RE.finditer(text):
            body, name = m.group(1), m.group(2)
            # 器件级 ops 不得出现名为 hw 的参数（数据缓冲 void *buf 是合法的）
            if re.search(r"\bhw\b", body):
                violations.append(f"{f.name}: {name} 出现 hw 参数（hw 属 PAL/LL 层，不进 HDI）")


def main() -> int:
    ap = argparse.ArgumentParser(description="HDI 一致性门禁")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    args = ap.parse_args()

    violations: list[str] = []
    check_error_codes(violations)
    check_annotations(violations)
    check_abi_pairs(violations)
    check_no_hw_in_ops(violations)

    if args.json:
        print(json.dumps({"violations": violations}, ensure_ascii=False, indent=2))
    else:
        if violations:
            for v in violations:
                print(f"[check_hdi] 违规：{v}")
            print(f"[check_hdi] {len(violations)} 处违规")
        else:
            print("[check_hdi] HDI 契约一致（错误码集中 / 标注齐全 / ABI 成对 / 无 hw 泄漏）")
    return 1 if violations else 0


if __name__ == "__main__":
    sys.exit(main())
