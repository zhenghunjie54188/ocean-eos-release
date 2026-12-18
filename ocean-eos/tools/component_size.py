#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
component_size.py —— 按组件 / 外设类汇总 ARM 对象文件的静态体积

为什么需要（V0.3 W2 复核发现）：
  eos_app 用 `-Wl,--gc-sections` 链接，demo 没引用的组件（net/fs/ota/proto）会被
  整段裁掉。所以量 ELF 看"关掉某组件省多少"恒为 0——不是组件没体积，是它们根本没
  进最终固件。要看"某组件用了会占多少"，只能量对象文件（.obj/.o），它不受
  gc-sections 影响，这才是 07 §7.6.2"预估量级"列的真正同口径实测值。

  于是有两张表，别混：
    ELF 体积（size_budget / trim_matrix）—— 最终固件真实占多少（含 gc-sections）
    组件体积（本脚本）                    —— 某个组件**被启用时**会占多少

用法：
  python3 tools/component_size.py --dir build/freertos
  python3 tools/component_size.py --dir build/trim/s1-lwip-pool --csv

退出码：0 正常；2 缺工具或找不到对象。
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys
from collections import defaultdict

ROOT = pathlib.Path(__file__).resolve().parent.parent

# 组件 → 对象文件路径特征（按此顺序匹配，先命中先归）
def classify(rel: str) -> str:
    p = rel.replace("\\", "/")
    if "eos_lwip.dir" in p:
        return "net"                       # 整个 lwIP 栈 + net 适配层
    # V0.4 W1：components/<子系统>/<组件>/src —— 取最后一级作为组件名
    m = re.search(r"/components/(?:[a-z0-9_]+/)?([a-z0-9_]+)/src/", p)
    if m:
        return m.group(1)
    if "driver/" in p:
        m = re.search(r"/platform/([a-z0-9_]+)_core\.c", p)
        if m:
            return "hdf:" + m.group(1)
        m = re.search(r"/controller/(?:host|stm32f4)/[a-z0-9_]+_([a-z0-9_]+)_ll\.c", p)
        if m:
            return "hdf:" + m.group(1)
        m = re.search(r"/platform/mcu/[a-z0-9_]+_([a-z0-9_]+)_ll\.c", p)
        if m:
            return "hdf:" + m.group(1)
        if "/peripheral/led.c" in p:
            return "hdf:gpio"
        if "/peripheral/sensor/" in p:
            return "hdf:i2c"
        if "/peripheral/storage/" in p:
            return "hdf:storage"
        return "hdf:core"
    if "kernel/kal/" in p or "kernel/rtos/" in p:
        return "osal"
    if "/foundation/" in p:
        return "fnd"
    if "freertos" in p.lower() or "FreeRTOS" in p:
        return "freertos"
    return "other"


def run_size(obj: pathlib.Path) -> tuple[int, int, int] | None:
    for tool in ("arm-none-eabi-size", "size"):
        try:
            out = subprocess.run([tool, "--format=berkeley", str(obj)],
                                 capture_output=True, text=True, timeout=30)
        except (FileNotFoundError, subprocess.TimeoutExpired):
            continue
        if out.returncode != 0:
            return None
        # berkeley 两行：表头 + "text data bss dec hex name"
        for line in out.stdout.splitlines():
            parts = line.split()
            if len(parts) >= 4 and all(re.fullmatch(r"\d+", x) for x in parts[:3]):
                return int(parts[0]), int(parts[1]), int(parts[2])
        return None
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description="按组件/外设类汇总 ARM 对象体积")
    ap.add_argument("--dir", required=True)
    ap.add_argument("--csv", action="store_true", help="只输出 CSV 行，不打印表格")
    args = ap.parse_args()

    d = pathlib.Path(args.dir)
    objs = list(d.glob("**/*.obj")) + list(d.glob("**/*.o"))
    if not objs:
        print(f"[component_size] 在 {d} 下找不到对象文件（先构建该目标）", file=sys.stderr)
        return 2

    sums: dict[str, list[int]] = defaultdict(lambda: [0, 0, 0])  # text, data, bss
    for o in objs:
        r = run_size(o)
        if r is None:
            continue
        key = classify(str(o.relative_to(d)))
        sums[key][0] += r[0]
        sums[key][1] += r[1]
        sums[key][2] += r[2]

    if not sums:
        print("[component_size] 没有对象文件能被解析", file=sys.stderr)
        return 2

    rows = []
    for key in sorted(sums):
        t, da, b = sums[key]
        ram = da + b
        flash = t + da
        rows.append((key, t, da, b, ram, flash))

    if args.csv:
        print("component,text,data,bss,ram,flash")
        for r in rows:
            print(f"{r[0]},{r[1]},{r[2]},{r[3]},{r[4]},{r[5]}")
        return 0

    print("\n组件 / 类                  text       data       bss        RAM       FLASH")
    print("─────────────────────────────────────────────────────────────────────────────")
    for key, t, da, b, ram, flash in rows:
        print(f"  {key:<22} {t:>8} {da:>8} {b:>8} {ram:>8} {flash:>8}")
    print("─────────────────────────────────────────────────────────────────────────────")
    print("单位：字节。RAM=data+bss，FLASH=text+data。")
    print("这是对象文件级的静态体积，不受 --gc-sections 影响；")
    print("最终固件里会不会真的占这么多，取决于有没有代码引用它。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
