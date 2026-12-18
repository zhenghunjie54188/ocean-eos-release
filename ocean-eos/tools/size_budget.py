#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
size_budget.py —— 体积预算检查

为什么需要（07-构建-选配与CI §7.6）：
  体积会悄悄涨。今天 28 KB，加个组件变 45 KB，没人会注意到——
  直到某天烧不进去或者 RAM 不够栈溢出。有基线才能发现"这次涨了 3 KB"。

三件事：
  1. 当前值 vs 预算（超标即失败）
  2. 较上次的增量（PR 里直接可见）
  3. 明细：text / data / bss 分列
  4. 每次测量的趋势：追加到 build/size-history.csv（不入库）

用法：
  python tools/size_budget.py --elf build/freertos/eos_app.elf --target freertos
  python tools/size_budget.py --elf build/freertos/eos_app.elf --target freertos --update
  python tools/size_budget.py --text "text data bss dec hex filename ..."   # 从已有输出解析
  python tools/size_budget.py --selftest

V0.3 W2 追加 --tag：裁剪测量时用它标注档位（base / s1-pool / s2-no-net …），
build/size-history.csv 末尾多一列。没有这一列时，全量构建与裁剪构建的行长得一样，
事后分不出"哪一行是哪一档"，delta 只能靠手记。

退出码：0 通过（或仅警告）；1 超预算。
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import subprocess
import sys
from datetime import datetime

ROOT = pathlib.Path(__file__).resolve().parent.parent
BASELINE = ROOT / "tools" / "size_baseline.json"
# 每次测量追加一行（build/ 已被 .gitignore）。RAM 当前不作为阻塞项，
# 但必须有趋势：裁剪前后的效果对比全靠这条曲线，事后补是补不出来的。
HISTORY = ROOT / "build" / "size-history.csv"

# 预算（字节）。
#   flash 128 KB：依据 08 §8.2 的 C 指标
#   ram   96 KB：**软上限**，不是目标值。理由（D-V2-9 与 07 §7.6.1）：
#      - V0.1 实测 49064 B / 56 KB 自划线（含 24 KB 栈池）；V0.2 加了 lwIP
#        （约 +18 KB）与 fs/ota/外设（约 +8 KB），56 KB 必然破。
#      - 芯片 128 KB，96 KB 占 75%，剩下 32 KB 给 6 个线程栈（2–4 KB/个）与堆。
#      - 之所以先定软上限而不追精确值：**还没到裁剪阶段**。等系统做完、按
#        07 §7.6.2 的开关表裁一遍，再按实测把这里改成终值（R5：先决策再改，
#        不先改代码再补理由）。
#      - 60% 分界（约 76 KB）才是"想要"的位置，超 96 KB 就必须立刻查。
BUDGET = {
    # ram 96 KB 是软上限（见上方说明）；终值等裁剪阶段实测后回填
    "freertos": {"flash": 128 * 1024, "ram": 96 * 1024},
    "native":   {"flash": 512 * 1024, "ram": 256 * 1024},
}

# 超过基线多少比例算"需要解释"
DELTA_WARN_PCT = 20.0


def run_size(elf: pathlib.Path) -> str:
    for tool in ("arm-none-eabi-size", "size"):
        try:
            out = subprocess.run([tool, "--format=berkeley", str(elf)],
                                 capture_output=True, text=True, timeout=30)
            if out.returncode == 0 and out.stdout.strip():
                return out.stdout
        except (FileNotFoundError, subprocess.TimeoutExpired):
            continue
    raise RuntimeError("找不到 size 工具（arm-none-eabi-size / size）")


def parse_berkeley(text: str):
    """解析 `size --format=berkeley` 的输出，返回 (text, data, bss)。"""
    # 形如：   text	   data	    bss	    dec	    hex	filename
    #          28692	    116	  78552	 107360	  1a360	eos_app
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 4 and all(re.fullmatch(r"\d+", p) for p in parts[:4]):
            return int(parts[0]), int(parts[1]), int(parts[2])
    raise RuntimeError("无法从 size 输出中解析 text/data/bss：\n" + text)


def append_history(target: str, text_b: int, data_b: int, bss_b: int, tag: str = "") -> None:
    """记录一次测量到 build/size-history.csv。失败绝不影响门禁结论。"""
    try:
        HISTORY.parent.mkdir(parents=True, exist_ok=True)
        new = not HISTORY.exists()
        with HISTORY.open("a", encoding="utf-8", newline="") as f:
            if new:
                f.write("date,target,flash,ram,text,data,bss,tag\n")
            f.write(f"{datetime.now().strftime('%Y-%m-%d %H:%M')},{target},"
                    f"{text_b + data_b},{data_b + bss_b},"
                    f"{text_b},{data_b},{bss_b},{tag}\n")
    except OSError:
        pass


def load_baseline() -> dict:
    if BASELINE.exists():
        try:
            return json.loads(BASELINE.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            pass
    return {}


def check(target: str, text_b: int, data_b: int, bss_b: int, update: bool,
          tag: str = "", history: bool = True) -> int:
    budget = BUDGET.get(target)
    if budget is None:
        print(f"[size] 未知 target {target!r}（可选：{', '.join(BUDGET)}）", file=sys.stderr)
        return 1

    flash = text_b + data_b
    ram = data_b + bss_b

    base = load_baseline()
    prev = base.get(target)

    print(f"[size] target={target}" + (f"  tag={tag}" if tag else ""))
    print(f"  FLASH  {flash:>8} B / {budget['flash']:>8} B  ({flash * 100.0 / budget['flash']:.1f}%)")
    print(f"  RAM    {ram:>8} B / {budget['ram']:>8} B  ({ram * 100.0 / budget['ram']:.1f}%)")
    print(f"  明细   text={text_b}  data={data_b}  bss={bss_b}")

    failed = False

    if flash > budget["flash"]:
        print(f"  ✘ FLASH 超预算 {flash - budget['flash']} B", file=sys.stderr)
        failed = True
    if ram > budget["ram"]:
        print(f"  ✘ RAM 超预算 {ram - budget['ram']} B", file=sys.stderr)
        failed = True

    if prev:
        d_flash = flash - prev.get("flash", 0)
        d_ram = ram - prev.get("ram", 0)
        sign = lambda v: f"{'+' if v >= 0 else ''}{v}"
        print(f"  较基线 flash {sign(d_flash)} B, ram {sign(d_ram)} B")

        for name, now, before in (("flash", flash, prev.get("flash", 0)),
                                  ("ram", ram, prev.get("ram", 0))):
            if before > 0 and abs(now - before) * 100.0 / before > DELTA_WARN_PCT:
                print(f"  ⚠ {name} 变化超过 {DELTA_WARN_PCT:.0f}%（{before} → {now}）", file=sys.stderr)
    else:
        print("  基线：首次记录")

    if history:
        append_history(target, text_b, data_b, bss_b, tag)

    if update:
        base[target] = {"flash": flash, "ram": ram,
                        "text": text_b, "data": data_b, "bss": bss_b}
        BASELINE.parent.mkdir(parents=True, exist_ok=True)
        BASELINE.write_text(json.dumps(base, indent=2, ensure_ascii=False) + "\n",
                            encoding="utf-8", newline="\n")
        print(f"  已更新基线 → {BASELINE.relative_to(ROOT)}")

    return 1 if failed else 0


def selftest() -> int:
    """判定器自检：不只看解析，还要看"超了会不会红"。

    V0.3 的教训是"判定逻辑写在 if 里就没法验证它到底会不会红"。exam.sh 已经把
    cov_verdict/ram_verdict 抽成纯函数并自带反例；这里补上体积门禁的同款自检，
    否则 check_all.sh 第 8 步红了也说不清是"真超了"还是"判定写错了"。
    """
    sample = ("   text\t   data\t    bss\t    dec\t    hex\tfilename\n"
              "  28692\t    116\t  78552\t 107360\t  1a360\teos_app\n")
    t, d, b = parse_berkeley(sample)
    ok = (t == 28692 and d == 116 and b == 78552)
    print("[size] selftest 解析", "OK" if ok else "失败",
          f"(text={t} data={d} bss={b})")

    lim = BUDGET["freertos"]["ram"]
    # 三档反例/正例：超 1 字节必红、恰好等于必绿（边界不误伤）、远低于必绿
    cases = (
        ("超软上限 1 B", (0, 0, lim + 1), 1),
        ("恰好等于上限", (0, 0, lim), 0),
        ("低于上限", (0, 0, lim // 2), 0),
    )
    for name, (tx, da, bs), want in cases:
        got = check("freertos", tx, da, bs, update=False, tag="selftest", history=False)
        good = (got == want)
        ok = ok and good
        print(f"[size] selftest {name}: 返回 {got}（期望 {want}）", "OK" if good else "失败")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--elf")
    ap.add_argument("--text", help="直接给 size 的输出文本（用于 CI 复用已有日志）")
    ap.add_argument("--target", default="freertos")
    ap.add_argument("--tag", default="", help="档位标签（如 base / s1-pool），写入 history 末列")
    ap.add_argument("--no-history", action="store_true", help="不写 size-history.csv（selftest/门禁用）")
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    if not args.elf and not args.text:
        print("[size] 需要 --elf 或 --text（或 --selftest）", file=sys.stderr)
        return 2

    try:
        if args.elf:
            elf = pathlib.Path(args.elf)
            if not elf.exists():
                print(f"[size] ELF 不存在：{elf}（先构建 ARM 目标："
                      "cmake --preset freertos && cmake --build build/freertos -j）",
                      file=sys.stderr)
                return 2
        text = args.text if args.text else run_size(pathlib.Path(args.elf))
        t, d, b = parse_berkeley(text)
    except RuntimeError as e:
        print(f"[size] {e}", file=sys.stderr)
        return 2

    return check(args.target, t, d, b, args.update, args.tag, history=not args.no_history)


if __name__ == "__main__":
    sys.exit(main())
