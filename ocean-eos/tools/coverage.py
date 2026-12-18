#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
coverage.py —— 覆盖率基线与门禁（V0.1 T2 / B1；V0.9 / V9-25 起可设阈值门禁）

统计范围：kernel/（kal+rtos+ext+utils+support）、driver/、foundation。组件与 app 靠集成测试覆盖，
混进来只会稀释核心层的信号。

  python tools/coverage.py              # 构建 + 跑测 + 出报告（默认只统计；阈值 70 仅提示）
  python tools/coverage.py --no-build   # 复用 build/native-cov
  python tools/coverage.py --gate       # 门禁：核心层每层行覆盖 >= 70%（豁免除外），低于即退出 1
  python tools/coverage.py --min 70     # 显式阈值（给了即按门禁判；与 --gate 同义）

门禁口径（V9-25）：
  - 阈值 DEFAULT_MIN = 70.0%（立项 §15 第 5 项拍板：核心模块行覆盖 ≥70%，允许豁免清单）
  - 逐层检查 kernel / driver / foundation 与合计；任一层低于阈值且未豁免 → 退出码 1
  - 豁免：tools/coverage_waivers.txt 每行 `<层或路径前缀> <理由>`；豁免项打印但不作为通过依据
  - 只有总体百分比时（lcov 路径）只判合计

依赖：gcovr 或 lcov（Ubuntu: apt install gcovr）
退出码：0 正常；1 低于阈值（--gate/--min）；2 缺工具或构建失败
"""

from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build" / "native-cov"
CORE = ["kernel", "driver", "foundation"]


def run(cmd: list[str]) -> int:
    print("  $ " + " ".join(cmd))
    return subprocess.run(cmd, cwd=ROOT).returncode


def build_and_test() -> int:
    print("== 1/3 配置 + 构建 ==")
    if run(["cmake", "--preset", "native-cov"]) != 0:
        return 1
    if run(["cmake", "--build", str(BUILD), "-j"]) != 0:
        return 1
    print("== 2/3 跑测 ==")
    if run(["ctest", "--test-dir", str(BUILD), "--output-on-failure"]) != 0:
        # 测挂了仍要出报告：覆盖率恰恰在失败时最有诊断价值
        print("⚠️  有测试失败——覆盖率照常统计，但基线不可信")
    return 0


DEFAULT_MIN = 70.0          # V9-25：核心模块行覆盖阈值（%）
WAIVERS = ROOT / "tools" / "coverage_waivers.txt"


def load_waivers() -> dict:
    """返回 {target: reason}；target 可为层名（kernel/driver/foundation）或路径前缀。"""
    out: dict = {}
    if not WAIVERS.is_file():
        return out
    for line in WAIVERS.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 1)
        if len(parts) == 2 and parts[1].strip():
            out[parts[0]] = parts[1].strip()
    return out


def table(per_dir: dict[str, list[int]]) -> dict:
    """打印分层表并返回 {层: pct, '_overall': pct, '_cov': cov, '_tot': tot}。"""
    print("\n  层                 覆盖行 / 总行      行覆盖")
    print("  ─────────────────────────────────────────────")
    cov = tot = 0
    res: dict = {}
    for d in CORE:
        c, tt = per_dir.get(d, [0, 0])
        cov, tot = cov + c, tot + tt
        pct = 100.0 * c / tt if tt else 0.0
        res[d] = pct
        print("  %-18s %6d / %-6d   %6.1f%%" % (d, c, tt, pct))
    print("  ─────────────────────────────────────────────")
    pct = 100.0 * cov / tot if tot else 0.0
    print("  %-18s %6d / %-6d   %6.1f%%" % ("核心层合计", cov, tot, pct))
    res["_overall"] = pct
    res["_cov"] = cov
    res["_tot"] = tot
    return res


def gcovr_report() -> dict | None:
    # 不加 --no-color：gcovr 5.0（Ubuntu 22.04）没有这个参数，输出本来也是管道
    cmd = ["gcovr", "--root", str(ROOT), "--txt",
           "--exclude", r"third_party/.*", "--exclude", r"build/.*"]
    for d in CORE:
        cmd += ["--filter", d]
    out = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    if out.returncode not in (0, 1):          # 1 = 有文件未覆盖，不算错
        print(out.stderr.strip(), file=sys.stderr)
        return None

    per_dir = {d: [0, 0] for d in CORE}       # [covered, total]
    for line in out.stdout.splitlines():
        # 行格式：<path> <Lines> <Exec> <Cover%> <Missing>
        m = re.match(r"^(\S.*?)\s+(\d+)\s+(\d+)\s+\d+%", line)
        if not m or not m.group(1).endswith((".c", ".h")):
            continue
        path = m.group(1).replace("\\", "/")
        for d in CORE:
            if path.startswith(d + "/"):
                per_dir[d][0] += int(m.group(3))
                per_dir[d][1] += int(m.group(2))
    if not any(t for _, t in per_dir.values()):
        print("⚠️  没解析到核心层文件——检查构建是否真的带 --coverage", file=sys.stderr)
        return None
    return table(per_dir)


def lcov_report() -> float | None:
    info, filt = BUILD / "coverage.info", BUILD / "coverage.core.info"
    quiet = ["--rc", "branch_coverage=0", "--quiet"]
    if run(["lcov", "--capture", "--directory", str(BUILD),
            "--output-file", str(info), *quiet]) != 0:
        return None
    if run(["lcov", "--extract", str(info), *[f"{ROOT}/{d}/*" for d in CORE],
            "--output-file", str(filt), *quiet]) != 0:
        return None
    out = subprocess.run(["lcov", "--summary", str(filt), "--rc", "branch_coverage=0"],
                         cwd=ROOT, capture_output=True, text=True)
    print(out.stdout.strip())
    m = re.search(r"lines\.*:\s*([\d.]+)%", out.stdout)
    return float(m.group(1)) if m else None


def gate_eval(res: dict, min_pct: float, waivers: dict) -> tuple[bool, list]:
    """按层判定门禁。返回 (ok, 明细行)。"""
    lines = []
    ok = True
    for d in CORE:
        if d not in res:
            continue
        pct = res[d]
        if d in waivers:
            lines.append(f"  豁免 {d}: {pct:.1f}% < {min_pct:.1f}%（{waivers[d]}）")
            continue
        good = pct + 1e-9 >= min_pct
        lines.append(f"  {'✔' if good else '✘'} {d}: {pct:.1f}% {'>=' if good else '<'} {min_pct:.1f}%")
        ok = ok and good
    return ok, lines


def main() -> int:
    ap = argparse.ArgumentParser(description="覆盖率基线/门禁（V9-25：--gate 阈值 70%）")
    ap.add_argument("--no-build", action="store_true", help="复用已有构建产物")
    ap.add_argument("--gate", action="store_true", help="启用门禁：每层行覆盖 >= 70%%（豁免除外）")
    ap.add_argument("--min", type=float, default=None,
                    help="行覆盖率下限（%%）。给了即按门禁判（与 --gate 同义）")
    ap.add_argument("--tools", choices=["auto", "gcovr", "lcov"], default="auto")
    args = ap.parse_args()

    if not args.no_build and build_and_test() != 0:
        return 2

    res = None
    if args.tools in ("auto", "gcovr") and shutil.which("gcovr"):
        res = gcovr_report()
    elif args.tools in ("auto", "lcov") and shutil.which("lcov"):
        pct = lcov_report()
        res = {"_overall": pct} if pct is not None else None
    else:
        print("❌ 缺工具：apt install gcovr（推荐）或 lcov", file=sys.stderr)
        return 2

    if res is None:
        return 2

    need_gate = args.gate or args.min is not None
    min_pct = args.min if args.min is not None else DEFAULT_MIN
    if not need_gate:
        print("\n（默认只统计；门禁用 --gate 或 --min。V9-25 阈值 %.0f%% + 豁免清单 %s）"
              % (DEFAULT_MIN, WAIVERS.relative_to(ROOT).as_posix()))
        return 0

    waivers = load_waivers()
    overall = res.get("_overall")
    if len(res) <= 2:          # 只有 _overall（lcov 路径）
        if overall is None:
            return 2
        good = overall + 1e-9 >= min_pct
        print("\n%s 核心层行覆盖 %.1f%% %s %.1f%%" %
              ("✅" if good else "❌", overall, ">=" if good else "<", min_pct))
        if good:
            return 0
        print("  豁免条目：%s" % (", ".join(waivers.keys()) or "（无）"))
        return 1

    ok, lines = gate_eval(res, min_pct, waivers)
    for ln in lines:
        print(ln)
    if overall is not None:
        print("  合计: %.1f%%（%d / %d 行）" % (overall, res.get("_cov", 0), res.get("_tot", 0)))
    for k, v in waivers.items():
        if k not in CORE:
            print(f"  豁免（路径前缀）{k}: {v}")
    if ok:
        print("\n✅ 覆盖率门禁通过（阈值 %.1f%%；豁免 %d 条）" % (min_pct, len(waivers)))
        return 0
    print("\n❌ 覆盖率未达阈值 %.1f%%（未豁免项见上；豁免写 %s：`<层> <理由>`）"
          % (min_pct, WAIVERS.relative_to(ROOT).as_posix()))
    return 1


if __name__ == "__main__":
    sys.exit(main())
