#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_board.py —— board.yaml → C 设备表（CLI 包装，V9-35 起规则在 eoslib.board）

用法：
  python tools/gen_board.py --board host                  # 生成 board/gen/
  python tools/gen_board.py --board host --check          # 只校验不写文件
  python tools/gen_board.py --selftest                    # 自测（不需要 YAML 可用）

规则/实现见 tools/eoslib/board.py；本文件只保留原命令行入口与输出格式。
"""

from __future__ import annotations

import argparse
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from eoslib import ROOT                                             # noqa: E402
from eoslib.board import (                                          # noqa: E402,F401
    DRIVER_CFG_TYPE, DRIVER_HOST_CLASS, HDF_INIT_MAX, HOST_CLASS_IFACE,
    HOST_ORDER, GEN_DIR, TARGETS_DIR,
    board_yaml_path, build, by_path_lookup, discover_drivers, host_class_of,
    list_boards, load_board, pin_value, render_devices, render_header, validate,
)
from eoslib.yamlmini import load_yaml                               # noqa: E402,F401


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--board", help="board/targets 下的 yaml 名（不含扩展名）")
    ap.add_argument("--out", default=str(GEN_DIR))
    ap.add_argument("--check", action="store_true", help="只校验，不写文件")
    ap.add_argument("--selftest", action="store_true", help="内置样例自测")
    args = ap.parse_args()

    drivers = discover_drivers()
    if not drivers:
        print("[gen_board] 未发现任何驱动（扫 driver/ 下的 hdf_driver_* 符号）", file=sys.stderr)
        return 1

    if args.selftest:
        sample = {
            "board": "selftest",
            "mcu": "host",
            "pin_aliases": {"LED_RUN": "PE0"},
            "devices": [
                {"path": "/dev/gpio/led_run", "driver": "gpio_pin", "role": "led.run",
                 "level": 1, "cfg": {"pin": "LED_RUN", "mode": "out"}},
                {"path": "/dev/led/run", "driver": "gpio_led", "role": "led.status",
                 "level": 3, "cfg": {"gpio_role": "led.run", "active_low": 0}},
            ],
        }
        errs = validate(sample, drivers)
        if errs:
            print("[gen_board] selftest 校验失败：")
            for e in errs:
                print("  " + e)
            return 1
        import tempfile
        out = pathlib.Path(tempfile.mkdtemp(prefix="gen_board_selftest_"))
        build(sample, drivers, out)
        hdr = (out / "board.h").read_text(encoding="utf-8")
        dev = (out / "board_devices.c").read_text(encoding="utf-8")
        ok = ("#define PIN_LED_RUN" in hdr and "0x0400u" in hdr
              and "board_register" in dev and ".init_level = 1u" in dev
              and "host_gpio_devices" in dev and "hdf_host_register" in dev
              and "hdf_driver_gpio_pin" in dev)
        print("[gen_board] selftest", "OK" if ok else "失败：产物内容不符")
        print(f"[gen_board] 产物目录（临时）：{out}")
        return 0 if ok else 1

    if not args.board:
        print("[gen_board] 需要 --board 或 --selftest", file=sys.stderr)
        return 2

    yml = TARGETS_DIR / f"{args.board}.yaml"
    if not yml.exists():
        print(f"[gen_board] 找不到 {yml}", file=sys.stderr)
        return 2

    board = load_yaml(yml)
    errs = validate(board, drivers)
    if errs:
        print(f"[gen_board] {yml.name} 校验失败（{len(errs)} 项）：", file=sys.stderr)
        for e in errs:
            print("  ✘ " + e, file=sys.stderr)
        return 1

    if args.check:
        print(f"[gen_board] {yml.name} 校验通过（{len(board['devices'])} 个设备）")
        return 0

    out = pathlib.Path(args.out)
    build(board, drivers, out)
    print(f"[gen_board] {yml.name} → {out}（{len(board['devices'])} 个设备）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
