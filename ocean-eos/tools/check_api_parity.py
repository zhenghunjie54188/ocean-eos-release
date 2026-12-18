#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_api_parity.py —— 契约只能加，不能悄悄减

为什么需要：
  V0.5 把 516 行的 `hdf.h` 拆成 10 个 `*_if.h`，把 `osal.h` 拆成 5 个 `kal_*.h`。
  拆分过程中漏掉一个声明，编译期**不会报**（没人调用它），下游才会以"未定义符号"
  或"隐式声明"的形式炸出来 —— 而那时已经过了几个月，没人记得是拆分时丢的。

  拆分那一次我靠人肉 `comm` 比对了 85 个 KAL 符号和 50 个 HDF 符号，确认没丢。
  人肉做一次可以，但不能指望下次还有人做。

做法：
  基线文件 `tools/api_baseline.txt` 记录"这些符号曾经在公开契约里"。
  每次检查扫当前所有公开头，缺一个就报错 —— 除非在 `tools/api_removed.txt`
  里显式登记（`符号  理由`），那种情况打印"已知移除"而不是失败。

  为什么只比"符号存在"不比签名：签名变化会在编译期直接报错（调用点类型不符），
  不需要这里重复；而"符号消失"是唯一编译期查不出来的那类。

用法：
  python3 tools/check_api_parity.py
  python3 tools/check_api_parity.py --update      # 把当前集合写成新基线（需人工确认）

退出码：0 无缺失 / 1 有缺失 / 2 输入问题
"""

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# 公开契约头的范围：只扫这些目录下的 .h。
# 内部头（framework/core）故意不在内 —— 它不属于契约，删改不该被这里约束。
CONTRACT_GLOBS = [
    "kernel/kal/include/*.h",
    "driver/hdi/include/*.h",
    "driver/framework/include/*.h",
    "driver/pal/include/*.h",
    "driver/adapter/osal/include/*.h",
    "foundation/include/*.h",
]

# 只认这三类前缀：KAL、驱动子系统、基础服务层
SYM_RE = re.compile(r"\b((?:osal|hdf|fnd)_[a-z0-9_]{2,})\b")

BASELINE = ROOT / "tools" / "api_baseline.txt"
REMOVED = ROOT / "tools" / "api_removed.txt"


def current_symbols() -> set:
    syms = set()
    for pat in CONTRACT_GLOBS:
        for f in sorted(ROOT.glob(pat)):
            text = f.read_text(encoding="utf-8", errors="ignore")
            # 去掉注释再抽，避免 "hdf_irq_*" 这种注释片段被当成符号
            text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
            text = re.sub(r"//[^\n]*", "", text)
            for m in SYM_RE.finditer(text):
                s = m.group(1)
                if s.endswith("_"):
                    continue
                syms.add(s)
    return syms


def load_set(path: pathlib.Path) -> set:
    if not path.exists():
        return set()
    out = set()
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        out.add(line.split()[0])
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true", help="把当前集合写为新基线")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    cur = current_symbols()
    if not cur:
        print("[api] 没扫到任何符号 —— 路径写错了？")
        return 2

    if args.update:
        old = load_set(BASELINE)
        BASELINE.write_text(
            "# 公开契约的符号基线（check_api_parity.py 用）\n"
            "# 每行一个符号。删掉一行等于宣布「这个接口不再对外」—— 请改 api_removed.txt 并写理由。\n"
            + "\n".join(sorted(cur)) + "\n",
            encoding="utf-8")
        print(f"[api] 基线已更新：{len(cur)} 个符号（原 {len(old)}）")
        return 0

    base = load_set(BASELINE)
    if not base:
        print(f"[api] 基线不存在：{BASELINE}")
        print("      首次使用：python3 tools/check_api_parity.py --update")
        return 2

    removed = load_set(REMOVED)
    missing = sorted(base - cur - removed)
    known_gone = sorted(base - cur & removed)
    added = sorted(cur - base)

    if not args.quiet:
        print(f"[api] 基线 {len(base)} 个 · 当前 {len(cur)} 个 · "
              f"新增 {len(added)} · 已知移除 {len(known_gone)}")
        if added:
            for s in added[:20]:
                print(f"  + {s}")
            if len(added) > 20:
                print(f"  …（另有 {len(added) - 20} 个）")
        for s in known_gone:
            print(f"  - {s}（已在 api_removed.txt 登记）")

    if missing:
        print(f"\n[api] 契约里少了 {len(missing)} 个符号：")
        for s in missing:
            print(f"  ✗ {s}")
        print("\n      两种可能：")
        print("        ① 拆分/改名时漏了 → 补回头文件")
        print("        ② 有意删除 → 写进 tools/api_removed.txt（一行：符号 + 理由）")
        print("      这一条拦的正是「没人调用所以编译不报」的静默丢失。")
        return 1

    print("[api] 契约无静默丢失")
    return 0


if __name__ == "__main__":
    sys.exit(main())
