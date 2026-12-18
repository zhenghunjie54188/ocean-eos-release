#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_api_freeze.py —— 接口冻结基线门禁（V0.9 / V9-30；配套 standards/07-接口冻结清单.md）

基线文件 `tools/api_frozen.txt`（`eos.api.frozen/1`）：所有公共头（api_index 全集）
的**函数声明 + 规范化签名**逐条落盘，作为 V1.0 接口冻结的机读基线。

规则（立项 §8.1「只增不改」）：
  - 冻结基线里有、当前头里没有 → 移除：**FAIL**（破坏性；须走 MAJOR 升版 + 变更审批）
  - 同名但签名变了 → **FAIL**（破坏性）
  - 当前新增、基线未登记 → 默认 **INFO**（只增不改允许；出包前 `--update` 刷新基线并登记
    07 清单）；`--strict` 时视为 FAIL（冻结后 / 发布门禁用）
  - 头文件本身消失 → 其条目按移除报出

用法：
  python3 tools/check_api_freeze.py            # 默认检查（增量为 INFO）
  python3 tools/check_api_freeze.py --strict   # 冻结态：新增也红（发布前）
  python3 tools/check_api_freeze.py --update   # 以当前公共头刷新基线（人工评审后提交）
  python3 tools/check_api_freeze.py --stat
退出码：0 通过 / 1 违规 / 2 输入缺失
"""

from __future__ import annotations

import argparse
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from eoslib import api_index                                     # noqa: E402

FROZEN = ROOT / "tools" / "api_frozen.txt"
HEADER = """# eos.api.frozen/1 —— V1.0 接口冻结基线（V9-30）
#
# 生成/刷新：python3 tools/check_api_freeze.py --update（评审后随提交入库）
# 门禁：python3 tools/check_api_freeze.py [--strict]（check_all 1n / check_release）
#
# 每行：<头文件相对路径> :: <函数名> :: <规范化签名>
# 语义：只增不改。删符号/改签名 = 破坏性变更（须升 MAJOR + 变更单）；
#       新增符号允许，但发布前必须 --update 并同步 07-接口冻结清单.md。
"""


def scan() -> dict:
    out = {}
    for path, rel, _grp in api_index.iter_public_headers():
        for f in api_index.parse_header(path):
            out[(rel, f["name"])] = f["signature"]
    return out


def load() -> dict:
    out = {}
    if not FROZEN.is_file():
        return out
    for line in FROZEN.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = [x.strip() for x in line.split("::")]
        if len(parts) != 3:
            continue
        out[(parts[0], parts[1])] = parts[2]
    return out


def write(entries: dict) -> None:
    lines = [HEADER.rstrip("\n")]
    for (rel, name), sig in sorted(entries.items()):
        lines.append(f"{rel} :: {name} :: {sig}")
    FROZEN.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true", help="以当前公共头刷新冻结基线")
    ap.add_argument("--strict", action="store_true", help="新增符号也视为失败（冻结态/发布前）")
    ap.add_argument("--stat", action="store_true", help="只打印统计")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    cur = scan()
    if not cur:
        print("[api-freeze] 未扫到公共头函数（路径错误？）", file=sys.stderr)
        return 2

    if args.update:
        write(cur)
        n_headers = len({k[0] for k in cur})
        print(f"[api-freeze] 基线已更新：{n_headers} 个头 / {len(cur)} 个函数声明 → {FROZEN.name}")
        return 0

    frozen = load()
    if not frozen:
        print(f"[api-freeze] 基线缺失或为空：{FROZEN}", file=sys.stderr)
        return 2

    if args.stat:
        print(f"[api-freeze] 基线 {len(frozen)} 条 / 当前 {len(cur)} 条 / "
              f"头 {len({k[0] for k in cur})} 个")
        return 0

    removed = sorted(k for k in frozen if k not in cur)
    changed = sorted(k for k in frozen if k in cur and cur[k] != frozen[k])
    added = sorted(k for k in cur if k not in frozen)

    if removed or changed or (args.strict and added):
        for rel, name in removed:
            print(f"[api-freeze] ✘ 移除：{rel} :: {name}")
        for rel, name in changed:
            print(f"[api-freeze] ✘ 签名变更：{rel} :: {name}")
            print(f"    旧：{frozen[(rel, name)]}")
            print(f"    新：{cur[(rel, name)]}")
        if args.strict:
            for rel, name in added:
                print(f"[api-freeze] ✘ 冻结后新增（未登记基线）：{rel} :: {name}")
        return 1

    if not args.quiet:
        msg = (f"[api-freeze] OK：基线 {len(frozen)} 条 · 当前 {len(cur)} 条 · "
               f"无移除/无签名变更")
        if added:
            msg += f" · 新增 {len(added)} 条（只增不改允许；出包前 --update 刷新基线）"
        print(msg)
    return 0


if __name__ == "__main__":
    sys.exit(main())
