#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
resolve_subsystems.py —— 子系统集解析（CLI 包装，V9-35 起规则在 eoslib.subsystems）

用法：
  python3 tools/resolve_subsystems.py --check
  python3 tools/resolve_subsystems.py --enable core-base,runtime --cmake build/gen/subsystems.cmake
  python3 tools/resolve_subsystems.py --enable all --cmake build/gen/subsystems.cmake

--enable 取值：all（默认）或集名逗号分隔。
退出码：0 通过；1 有问题。
"""

from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from eoslib import ROOT                                             # noqa: E402,F401
from eoslib.subsystems import (                                     # noqa: E402,F401
    ALL_SETS, FND_DIR, MEMBER_DEPS, SET_REQUIRED_MEMBERS, SET_STAGE,
    STAGE_NAMES, SRC_DIR, SUBS_DIR, all_members, check, collect_files,
    emit_cmake, load_sets, member_info, member_src, normalize_enable,
    normalize_members, selected_members, set_member_names,
)
from eoslib.yamlmini import load_yaml                                # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser(description="子系统集解析与构建声明生成")
    ap.add_argument("--enable", default="all",
                    help="启用的子系统集，逗号分隔；all=全部（默认）")
    ap.add_argument("--cmake", help="生成构建声明文件的路径")
    ap.add_argument("--check", action="store_true", help="只校验，不生成")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--config", metavar="YAML",
                    help="config/project.yaml：从其 subsystems + members 读集/成员选择"
                         "（旧 components-*.yaml 无 subsystems 字段时忽略，仍按 --enable）")
    args = ap.parse_args()

    sets, errs = load_sets()
    if errs:
        print(f"[subsys] 清单读取失败（{len(errs)} 项）：", file=sys.stderr)
        for e in errs:
            print("  ✘ " + e, file=sys.stderr)
        return 1

    enabled = normalize_enable(args.enable)
    members = None
    if args.config:
        cfgp = pathlib.Path(args.config)
        if not cfgp.is_absolute():
            cfgp = ROOT / cfgp
        if cfgp.is_file():
            try:
                cfg = load_yaml(cfgp) or {}
            except Exception as e:  # noqa: BLE001
                print(f"[subsys] --config 解析失败：{cfgp}（{e}）", file=sys.stderr)
                return 1
            if isinstance(cfg, dict) and "subsystems" in cfg:
                enabled = normalize_enable(cfg.get("subsystems"))
                members = cfg.get("members")

    errs = check(sets, enabled, members)
    _, by_set, file_errs = collect_files(sets, members)
    errs += file_errs

    if errs:
        print(f"[subsys] 校验失败（{len(errs)} 项）：", file=sys.stderr)
        for e in errs:
            print("  ✘ " + e, file=sys.stderr)
        return 1

    n_files = sum(len(by_set.get(s, [])) for s in enabled)

    if args.cmake and not args.check:
        emit_cmake(pathlib.Path(args.cmake), sets, by_set, enabled, members)
        if not args.quiet:
            print(f"[subsys] 已生成构建声明 {args.cmake}")

    if not args.quiet:
        print(f"[subsys] 启用 {len(enabled)} 个集 / {n_files} 个源文件："
              f"{', '.join(enabled)}")
        if members is not None:
            nm = normalize_members(members, sets)
            for sname in ALL_SETS:
                if sname in sets:
                    print(f"  {sname:10s} 成员：{', '.join(nm.get(sname, []))}")
        for name in ("core-base", "runtime", "hardware", "enhanced"):
            if name not in sets:
                continue
            d = sets[name]
            mark = "启用" if name in enabled else "裁掉"
            print(f"  {name:10s} {d.get('label','')}  ({mark}, "
                  f"stage={STAGE_NAMES[d['stage']]}, {len(by_set.get(name, []))} 个 .c)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
