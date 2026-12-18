#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_c99.py —— 标准 C API 门禁（V0.8 / V8-25）

检查范围：framework/include/*.h、三子系统对外头（sensor.h / gui.h / audio.h）、
          foundation/include/*.h（服务层公共头）、driver/hdi/include/*.h。

检查三件事：
  1. 公共头全部有 extern "C" 保护
  2. 公共头不出现 GNU 扩展（__attribute__ / __typeof__ / typeof / __asm__）
  3. 每个头在 `cc -std=c99 -pedantic -Wall -Werror -fsyntax-only` 下无告警
     （不依赖 GNU/C11 扩展；位宽用 stdint.h 固定宽度类型）

用法：
  python3 tools/check_c99.py
  python3 tools/check_c99.py --quiet
退出码：0 通过；1 有违规；2 缺 C 编译器（前提缺失）
"""

from __future__ import annotations

import argparse
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent

GLOBS = [
    "framework/include/*.h",
    "foundation/include/*.h",
    "driver/hdi/include/*.h",
]

INC_DIRS = [
    "framework/include",
    "foundation/include",
    "kernel/kal/include",
    "driver/hdi/include",
    "driver/framework/include",
    "driver/pal/include",
    "driver/adapter/osal/include",
]

GNU_RE = re.compile(r"\b(__attribute__|__typeof__|typeof|__asm__|__inline__)\b")


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def find_cc() -> str | None:
    for cand in (os.environ.get("CC"), "gcc", "cc", "clang"):
        if cand and shutil.which(cand):
            return cand
    return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    headers: list[pathlib.Path] = []
    for pat in GLOBS:
        headers.extend(sorted(ROOT.glob(pat)))
    if not headers:
        print("[check_c99] 没扫到任何公共头", file=sys.stderr)
        return 2

    errs: list[str] = []
    for h in headers:
        rel = h.relative_to(ROOT).as_posix()
        code = strip_comments(h.read_text(encoding="utf-8", errors="ignore"))
        if 'extern "C"' not in code:
            errs.append(f"{rel}: 缺 extern \"C\" 保护")
        m = GNU_RE.search(code)
        if m:
            errs.append(f"{rel}: 公共头出现 GNU 扩展 {m.group(1)}")

    cc = find_cc()
    compiled = 0
    if cc is None:
        print("[check_c99] 未找到 C 编译器（gcc/cc/clang）：无法验证 -std=c99 -pedantic",
              file=sys.stderr)
        return 2

    inc_flags = []
    for d in INC_DIRS:
        p = ROOT / d
        if p.is_dir():
            inc_flags.extend(["-I", str(p)])

    with tempfile.TemporaryDirectory(prefix="eos_c99_") as td:
        for h in headers:
            rel = h.relative_to(ROOT).as_posix()
            src = pathlib.Path(td) / "probe.c"
            # 加一个外部声明：纯宏头（samgr_ids.h / version.h 等）单独编译时
            # 否则触发 -pedantic "ISO C forbids an empty translation unit"
            src.write_text(f'#include "{h.as_posix()}"\nint eos_c99_probe_dummy;\n',
                           encoding="utf-8")
            cmd = [cc, "-std=c99", "-pedantic", "-Wall", "-Werror",
                   "-fsyntax-only", *inc_flags, str(src)]
            p = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
            compiled += 1
            if p.returncode != 0:
                msg = (p.stderr or p.stdout).strip().splitlines()
                tail = msg[0] if msg else "编译失败"
                errs.append(f"{rel}: -std=c99 -pedantic 不通过：{tail}")

    if errs:
        for e in errs:
            print(f"[check_c99] ✘ {e}")
        print(f"[check_c99] {len(errs)} 处违规（{len(headers)} 个公共头，编译 {compiled} 个）")
        return 1

    if not args.quiet:
        print(f"[check_c99] OK：{len(headers)} 个公共头 extern \"C\" / 无 GNU 扩展 / "
              f"-std=c99 -pedantic -Wall 无告警")
    return 0


if __name__ == "__main__":
    sys.exit(main())
