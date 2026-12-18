#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
resolve_components.py —— 组件选配解析（CLI 包装，V9-35 起规则在 eoslib.components）

用法：
  python3 tools/resolve_components.py --check
  python3 tools/resolve_components.py --check --target freertos --board stm32f4ve-devebox
  python3 tools/resolve_components.py --emit build/gen --cmake build/gen/components.cmake
  python3 tools/resolve_components.py --config config/components-min.yaml --check

--config 默认 config/project.yaml（V0.9 单一配置载体）；旧 config/components-*.yaml
仍可读（两者都按 `components:` 段取 CLOSURE 的选题列表）。

退出码：0 通过；1 有问题。
"""

from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from eoslib import ROOT                                             # noqa: E402,F401
from eoslib.components import (                                     # noqa: E402,F401
    BOARD_DIR, COMP_DIR, CONF, OSAL_CAPS, PART_BUNDLES, SUBSYSTEMS,
    _cmake_list, check, check_parts, emit_cmake, emit_headers,
    expand_includes, expand_sources, load_board_roles, load_bundles,
    load_selection, resolve,
)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--target", default="native")
    ap.add_argument("--board", default="host")
    ap.add_argument("--config", default=None, metavar="YAML",
                    help="选配清单（默认 config/project.yaml；旧 components-*.yaml 兼容）")
    ap.add_argument("--emit", metavar="DIR", help="生成 config_components.h / config_options.h")
    ap.add_argument("--cmake", metavar="FILE", help="生成 components.cmake（构建声明）")
    ap.add_argument("--allow-missing-services", action="store_true",
                    help="板上缺服务/角色时降级为 warning（CMake 配置期用）")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    conf = pathlib.Path(args.config) if args.config else CONF
    if not conf.is_absolute():
        conf = ROOT / conf

    pkgs, load_errs = load_bundles()
    if not pkgs and not load_errs:
        print("[resolve] components/<子系统>/<组件>/bundle.json 一个都没有", file=sys.stderr)
        return 1

    sel = load_selection(conf)
    errs, warns = check(sel, pkgs, args.target, args.board, args.allow_missing_services)
    errs = load_errs + errs
    check_parts(errs)

    if errs:
        print(f"[resolve] 校验失败（{len(errs)} 项）：", file=sys.stderr)
        for e in errs:
            print("  ✘ " + e, file=sys.stderr)
        return 1

    for w in warns:
        print(f"[resolve] ⚠ {w}", file=sys.stderr)

    closure, _ = resolve(sel, pkgs)
    if not args.quiet:
        print(f"[resolve] {len(sel)} 个选配 → 闭包 {len(closure)} 个组件："
              f"{', '.join(sorted(closure))}")

    if args.cmake:
        emit_cmake(pathlib.Path(args.cmake), closure, pkgs, args.target, args.board, conf)
        if not args.quiet:
            print(f"[resolve] 已生成构建声明 {args.cmake}")

    if args.emit:
        emit_headers(pathlib.Path(args.emit), closure, pkgs)
        if not args.quiet:
            print(f"[resolve] 已生成 {args.emit}/config_components.h 与 config_options.h")

    return 0


if __name__ == "__main__":
    sys.exit(main())
