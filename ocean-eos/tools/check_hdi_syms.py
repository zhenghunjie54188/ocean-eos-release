#!/usr/bin/env python3
"""check_hdi_syms.py —— .c 用到的 HDI 符号，必须经由它自己 include 的头拿到

为什么需要这条：
    C 语言允许"靠别人 include 过，我就能用"——只要某个头间接把符号带进来。
    这在单一头时代很省事，但一旦拆头（V0.7 把装配期契约从 driver_framework.h
    拆到 hdf_system_if.h、把句柄操作拆到 hdf_types.h），隐式传递就会断，
    而且断在编译期、一次报一片，很难一眼看出"是拆头拆漏了"。

    实测连续踩了四次：
      1. fnd_ext.h 拆出来后 net_lwip.c 丢了 fnd_err.h 的错误码
      2. 只迁 hdf_device_get_role，漏了 put/ops/service_check/caps
      3. 声明插在 hdf_device_t 定义之前
      4. ota/kv/fs 换成 hdi 头后漏了 flash_if.h

    前两条 check_deps 查不到（它只看头文件自包含），第三条靠编译，
    第四条本脚本能查。

判定方式：
    对每个 .c：
      used      = 它用到的、能在 driver/hdi/include/*.h 里找到声明的符号
      covered   = 它 include 的 HDI 头的传递闭包
      missing   = used - covered  → 报错

    只查 HDI（driver/hdi/include）。PAL 的 hdf_*_set_ll 不在 HDI，不参与。

用法：
    python tools/check_hdi_syms.py            # 全量检查
    python tools/check_hdi_syms.py --quiet    # 只报数量
退出码：0 = 无缺失；1 = 有缺失
"""

from __future__ import annotations

import argparse
import collections
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# 标准类型不算 HDI 符号（它们在 libc 头里，每个 .c 自己会带）
STD_TYPES = re.compile(
    r"^(?:u?int\d+_t|u?intptr_t|size_t|ssize_t|ptrdiff_t|bool|char|float|double|va_list)$"
)

INC_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')
SYM_RE = re.compile(r"\b([a-z_][a-z0-9_]*_(?:t|ops))\b|\b(HDF_[A-Z0-9_]+)\b")

SCAN_DIRS = ("foundation/src", "components")


def load_hdi():
    hdi = ROOT / "driver" / "hdi" / "include"
    return {h.name: h.read_text(encoding="utf-8", errors="ignore") for h in hdi.glob("*.h")}


def build_index(hdrs):
    sym2hdr: dict[str, set[str]] = collections.defaultdict(set)
    for name, txt in hdrs.items():
        for m in SYM_RE.finditer(txt):
            sym = m.group(1) or m.group(2)
            if sym and not STD_TYPES.match(sym):
                sym2hdr[sym].add(name)
    return sym2hdr


def closure(header: str, hdrs, seen=None) -> set[str]:
    seen = seen if seen is not None else set()
    if header in seen:
        return seen
    seen.add(header)
    for line in hdrs.get(header, "").splitlines():
        m = INC_RE.match(line)
        if m:
            dep = m.group(1).split("/")[-1]
            if dep in hdrs:
                closure(dep, hdrs, seen)
    return seen


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    hdrs = load_hdi()
    if not hdrs:
        print("[hdi_syms] 找不到 driver/hdi/include/*.h", file=sys.stderr)
        return 1

    sym2hdr = build_index(hdrs)

    total = 0
    for base in SCAN_DIRS:
        for f in sorted((ROOT / base).rglob("*.c")):
            txt = f.read_text(encoding="utf-8", errors="ignore")
            incs = {m.group(1).split("/")[-1] for m in (INC_RE.match(l) for l in txt.splitlines()) if m}
            covered: set[str] = set()
            for i in incs:
                if i in hdrs:
                    covered |= closure(i, hdrs)

            used = {m.group(1) or m.group(2) for m in SYM_RE.finditer(txt)}
            used = {s for s in used if s in sym2hdr and not STD_TYPES.match(s)}
            missing = {s: sym2hdr[s] for s in used if not (sym2hdr[s] & covered)}
            if missing:
                total += 1
                if not args.quiet:
                    print(f"\n{f.relative_to(ROOT).as_posix()}")
                    for s, hs in sorted(missing.items()):
                        print(f"    {s:18s} 需 #include -> {', '.join(sorted(hs))}")

    if total:
        print(f"\n[hdi_syms] {total} 个文件用到了 HDI 符号却没引对应头（隐式传递在拆头后会断）",
              file=sys.stderr)
        return 1
    print("[hdi_syms] 所有 .c 的 HDI 符号都有显式来源")
    return 0


if __name__ == "__main__":
    sys.exit(main())
