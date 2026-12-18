#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_license.py —— 开源合规与许可证门禁（V0.9 / V9-42）

查四件事：
  1. 根 LICENSE / NOTICE / THIRD_PARTY.md 齐全（随仓库/发布包分发）
  2. 随包第三方目录（third_party/...）带 LICENSE*/COPYING* 文件，且识别出的许可在白名单内
  3. 源码 / 脚本 / 配置中不得出现 GPL / AGPL 许可文本（0 命中）
  4. --package DIR：发布包内 LICENSE + NOTICE + THIRD_PARTY.md 齐全（供 check_release.py 调用）

白名单：MIT / BSD-2-Clause / BSD-3-Clause / Apache-2.0 / ISC / Zlib / Public Domain

用法：
  python3 tools/check_license.py
  python3 tools/check_license.py --quiet
  python3 tools/check_license.py --json
  python3 tools/check_license.py --package /path/to/unpacked-release
退出码：0 通过；1 有违规；2 前提缺失
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent      # ocean-eos/
REPO = ROOT.parent                                         # 仓库根（LICENSE / NOTICE / THIRD_PARTY.md）

ROOT_FILES = ("LICENSE", "NOTICE", "THIRD_PARTY.md")

WHITELIST = {
    "MIT", "BSD-2-Clause", "BSD-3-Clause", "Apache-2.0",
    "ISC", "Zlib", "Public Domain",
}

# 随包分发的第三方目录（相对 ocean-eos/）。新增时必须同步 06-第三方许可证.md / THIRD_PARTY.md / NOTICE。
BUNDLED = {
    "third_party/freertos/FreeRTOS-Kernel": "FreeRTOS-Kernel",
    "third_party/lwip": "lwIP",
}

# 扫描 GPL/AGPL 文本的文件后缀（不扫 .md 文档与 third_party 原文）
CODE_EXT = {".c", ".h", ".py", ".sh", ".cmake", ".json", ".yaml", ".yml", ".txt", ".in"}
SKIP_DIRS = {"build", ".git", "third_party", "__pycache__", ".workbuddy", "coverage"}
# 拆串拼装：避免本脚本自身源码命中自身扫描（白名单注释仍可读）
FORBIDDEN = (
    "gnu " + "general public license",
    "gnu " + "affero general public license",
    "spdx-license-identifier: " + "gpl",
    "spdx-license-identifier: " + "agpl",
)


def detect_license(text: str) -> str:
    t = text.lower()
    if ("gnu " + "affero general public license") in t:
        return "AGPL-3.0"
    if ("gnu " + "general public license") in t:
        if "version 3" in t:
            return "GPL-3.0"
        if "version 2" in t:
            return "GPL-2.0"
        return "GPL-UNKNOWN"
    if "apache license" in t and "version 2.0" in t:
        return "Apache-2.0"
    if "permission is hereby granted, free of charge" in t:
        return "MIT"
    if "redistribution and use in source and binary forms" in t:
        # BSD-3 第三条款有两种常见写法（"Neither the name…" / "The name of the author may not be used…"）
        if ("neither the name" in t or "name of the author may not be used" in t
                or "name of the copyright holder may not be used" in t):
            return "BSD-3-Clause"
        return "BSD-2-Clause"
    if "permission to use, copy, modify, and/or distribute" in t:
        return "ISC"
    if "this software is provided 'as-is'" in t or 'this software is provided "as-is"' in t:
        return "Zlib"
    if "free and unencumbered software released into the public domain" in t:
        return "Public Domain"
    return "UNKNOWN"


def find_license_files(d: pathlib.Path) -> list:
    out = []
    for p in sorted(d.iterdir()):
        if p.is_file() and re.match(r"(?i)^(licen[cs]e|copying)(\.|$)", p.name):
            out.append(p)
    return out


def check_bundled(errs: list, details: list) -> None:
    for rel, label in sorted(BUNDLED.items()):
        d = ROOT / rel
        if not d.is_dir():
            errs.append(f"随包第三方目录不存在：ocean-eos/{rel}（{label}）")
            continue
        files = find_license_files(d)
        if not files:
            errs.append(f"ocean-eos/{rel}: 缺少 LICENSE / COPYING 许可文件（{label}）")
            continue
        lic = detect_license(files[0].read_text(encoding="utf-8", errors="ignore"))
        details.append({"component": label, "path": rel,
                        "license_file": files[0].name, "license": lic})
        if lic not in WHITELIST:
            errs.append(f"ocean-eos/{rel}: 许可 {lic} 不在白名单 {sorted(WHITELIST)}（{label}）")


def scan_forbidden(errs: list, stats: dict) -> None:
    hits = 0
    scanned = 0
    for p in ROOT.rglob("*"):
        if not p.is_file():
            continue
        try:
            rel_parts = p.relative_to(ROOT).parts
        except ValueError:
            continue
        if any(part in SKIP_DIRS for part in rel_parts):
            continue
        if p.suffix.lower() not in CODE_EXT and p.name not in ("CMakeLists.txt", "Doxyfile"):
            continue
        if p.suffix.lower() in (".txt",) and p.name.lower().startswith(("license", "copying")):
            continue
        try:
            text = p.read_text(encoding="utf-8", errors="ignore").lower()
        except OSError:
            continue
        scanned += 1
        for pat in FORBIDDEN:
            if pat in text:
                errs.append(f"{p.relative_to(ROOT).as_posix()}: 出现禁止许可文本 '{pat}'（GPL/AGPL 不得引入）")
                hits += 1
                break
    stats["scanned_files"] = scanned
    stats["gpl_hits"] = hits


def check_root_files(errs: list, base: pathlib.Path) -> None:
    for name in ROOT_FILES:
        if not (base / name).is_file():
            errs.append(f"缺少 {name}（{base}）")


def run_checks(package: pathlib.Path | None) -> tuple[list, dict, list]:
    errs: list = []
    stats: dict = {}
    details: list = []

    if package is not None:
        base = package.resolve()
        if not base.is_dir():
            return [f"发布包目录不存在：{base}"], stats, details
        check_root_files(errs, base)
        for req in ("LICENSE", "NOTICE", "THIRD_PARTY.md"):
            f = base / req
            if f.is_file() and f.stat().st_size == 0:
                errs.append(f"发布包内 {req} 为空文件")
        stats["package"] = str(base)
        return errs, stats, details

    check_root_files(errs, REPO)
    check_bundled(errs, details)
    scan_forbidden(errs, stats)
    stats["bundled"] = details
    return errs, stats, details


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--package", metavar="DIR",
                    help="核对已解包的发布包目录（LICENSE/NOTICE/THIRD_PARTY.md）")
    args = ap.parse_args()

    pkg = pathlib.Path(args.package) if args.package else None
    errs, stats, details = run_checks(pkg)

    if args.json:
        print(json.dumps({"errors": errs, "stats": stats, "third_party": details},
                         ensure_ascii=False, indent=1))
    elif errs:
        for e in errs:
            print(f"[check_license] ✘ {e}")
    elif not args.quiet:
        if pkg is not None:
            print(f"[check_license] OK：发布包 {stats.get('package')} 内 LICENSE / NOTICE / THIRD_PARTY.md 齐全")
        else:
            desc = "，".join(f"{d['component']}={d['license']}" for d in details)
            print(f"[check_license] OK：LICENSE / NOTICE / THIRD_PARTY.md 齐全 · "
                  f"第三方许可白名单通过（{desc}） · "
                  f"GPL/AGPL 源码 0（扫描 {stats.get('scanned_files', 0)} 个文件）")

    if errs:
        print(f"[check_license] {len(errs)} 处违规")
        return 1
    if args.quiet and not args.json:
        print("[check_license] 许可证与合规检查通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
