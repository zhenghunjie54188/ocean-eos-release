#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_kal_abi.py —— KAL 契约 vs 各 RTOS 实现的一致性检查（D-V5-17）

为什么需要这个工具：
  D-V5-15 把接口收成一处（kernel/kal/include 的 5 个头），实现分散到
  kernel/rtos/<os>/kal/。接口单一解决了"声明漂移"，但换来了另一个风险：
  **某个 RTOS 的实现漏了一个函数** —— 上板才在链接期炸，而那时离改动已经很远。

工具做三件事：
  1. 从契约头里抽 osal_* 声明清单（唯一的真值）
  2. 从各实现的 .c 里抽 osal_* 定义清单
  3. 双向比对：缺的（会导致链接失败）与多的（契约外的私有扩展）

「多出来的」按警告处理而不是错误：某些 port 会提供契约外的诊断函数
（如 stat 的扩展），只要不导出到公共头就不算违约。

用法：
  python3 tools/check_kal_abi.py            # 全量
  python3 tools/check_kal_abi.py --quiet
退出码：0 = 所有实现都覆盖契约；1 = 有缺失。
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KAL_DIR = ROOT / "kernel" / "kal" / "include"
RTOS_DIR = ROOT / "kernel" / "rtos"

# 允许不实现的契约函数：文档性/由 weak 默认实现提供（support/security/panic.c、utils/err.c）
PROVIDED_ELSEWHERE = {
    "osal_panic",        # support/security/panic.c（weak，可被覆盖）
    "osal_err_str",      # kernel/utils/err.c
    "osal_version",      # 各 rtos 自行实现，但允许个别 port 暂缺（utils 也有默认）
    "app_init",          # 应用侧提供
    "app_start",         # 应用侧提供
    # 动态创建：这两项在契约里受 OSAL_ENABLE_DYNAMIC 保护（C7），
    # 默认静态分配，因此"没实现"是设计而不是缺失。
    "osal_thread_create",
    "osal_mutex_create",
    # 诊断类：与 RTOS 无关，由 kernel/components/backtrace 提供一份实现即可。
    # 列入豁免不是"放过缺失"，而是"这份符号本来就不属于任何 RTOS 实现"。
    "osal_backtrace_capture",
    "osal_backtrace_scan",
}

DECL_RE = re.compile(r"^\s*(?:extern\s+)?(?:const\s+)?[A-Za-z_][A-Za-z0-9_ \*]*\b(osal_[a-z0-9_]+)\s*\(",
                     re.MULTILINE)
# 定义：行首的返回类型 + 函数名 + 参数表，后面允许紧跟 "{"（单行实现）
DEF_RE = re.compile(r"^\s*(?:static\s+)?(?:inline\s+)?[A-Za-z_][A-Za-z0-9_ \*]*\b"
                    r"(osal_[a-z0-9_]+)\s*\([^)]*\)\s*(?:\{|$)",
                    re.MULTILINE)


def contract_symbols() -> tuple[set[str], str]:
    syms: set[str] = set()
    blob = b""
    for h in sorted(KAL_DIR.glob("kal*.h")):
        text = h.read_text(encoding="utf-8")
        blob += text.encode("utf-8")
        for m in DECL_RE.finditer(text):
            syms.add(m.group(1))
    digest = hashlib.sha256(blob).hexdigest()[:12]
    return syms, digest


def impl_symbols(path: Path) -> set[str]:
    text = path.read_text(encoding="utf-8")
    # 去掉注释块，避免把注释里的示例函数名算成定义
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", "", text)
    return {m.group(1) for m in DEF_RE.finditer(text)}


def implementations() -> list[Path]:
    """各 RTOS 的 KAL 实现文件。

    port/posix/kal_port.c 是 `#include ../../kal/kal_port.c` 的薄壳：符号来自上层
    文件，本身一个定义也没有。必须按「薄壳」识别并跳过，否则会被算成
    "一个 rtos 缺 60 个函数" 的假警报 —— 假警报比没有检查更糟。
    """
    out: list[Path] = []
    for os_dir in sorted(p for p in RTOS_DIR.iterdir() if p.is_dir()):
        for f in sorted(os_dir.rglob("*.c")):
            if not f.name.startswith("kal"):
                continue
            text = f.read_text(encoding="utf-8", errors="ignore")
            body = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
            body = re.sub(r"//[^\n]*", "", body)
            if not re.search(r"\bosal_\w+\s*\(", body):
                continue          # 纯薄壳：符号不在这里
            out.append(f)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    contract, digest = contract_symbols()
    if not contract:
        print("[kal_abi] 契约里没抽到任何 osal_* 声明 —— 头文件路径变了？", file=sys.stderr)
        return 1

    impl_files = implementations()
    if not impl_files:
        print("[kal_abi] 没找到任何实现（kernel/rtos/*/kal/*.c）", file=sys.stderr)
        return 1

    # 按 RTOS 聚合：一个 RTOS 可能有多份 .c（V0.6 起会拆 5 个）
    per_os: dict[str, set[str]] = {}
    for f in impl_files:
        rel = f.relative_to(RTOS_DIR).parts
        os_name = rel[0]
        if os_name == "freertos" and "posix" in rel:
            os_name = "freertos(port/posix)"
        per_os.setdefault(os_name, set()).update(impl_symbols(f))

    expected = contract - PROVIDED_ELSEWHERE
    bad = 0
    print(f"[kal_abi] 契约符号 {len(contract)} 个，指纹 {digest}")

    for os_name, syms in sorted(per_os.items()):
        missing = sorted(expected - syms)
        extra = sorted(syms - contract)
        status = "OK" if not missing else f"缺 {len(missing)}"
        print(f"  {os_name:<22} 实现 {len(syms):>3} 个 → {status}")
        if missing:
            bad += 1
            for m in missing:
                print(f"      MISSING {m}")
        if extra and not args.quiet:
            print(f"      （契约外扩展 {len(extra)} 个：{', '.join(extra[:8])}"
                  f"{' …' if len(extra) > 8 else ''}）")

    if bad:
        print(f"\n[kal_abi] {bad} 个实现对契约覆盖不全 —— 上板会在链接期失败")
        return 1

    if not args.quiet:
        print("[kal_abi] 全部实现覆盖契约")
    return 0


if __name__ == "__main__":
    sys.exit(main())
