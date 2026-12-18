#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_api.py —— 公共头 API 契约门禁（V0.8 框架头 + V0.9 / V9-38 全公共头分组）

查八件事：
  1. 目录 / 头文件齐全（framework/include/{framework,ability,app,want,launcher,svc}.h）
  2. framework.h 定义 FRAMEWORK_API_VERSION == 1
  3. 公共头都有 extern "C" 包裹
  4. 每个函数声明前都有 @pre / @post / @isr（扫描 framework/include/*.h 与
     re-export 的 fnd_ability.h / fnd_app.h）
  5. 不透明句柄不被暴露：公共头不得定义 struct fnd_app_ctx { ... } 实体
  6. 公共头不出现 GNU 扩展（__attribute__ / __typeof__ 等）
  7. （V9-38）每个公共头（eoslib.api_index 扫描全集）都必须在注释里声明
     `@ingroup group_xxx`，且该分组能映射到组件 / 子系统 / 常驻层（GROUP_DEFS）；
     缺标签或贴了未登记分组即红
  8. （V9-38）头里声明的 @ingroup 必须与路径归属（api_index.classify_header）一致，
     防「标签贴错组 → 裁剪后索引显示可用、实际编不进去」

用法：
  python3 tools/check_api.py            # 全量检查
  python3 tools/check_api.py --quiet    # 只输出结论
退出码：0 通过；1 有缺失；2 前提缺失
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
FW_INC = ROOT / "framework" / "include"
FND_INC = ROOT / "foundation" / "include"

sys.path.insert(0, str(ROOT / "tools"))
from eoslib import api_index                                     # noqa: E402

REQUIRED = ("framework.h", "ability.h", "app.h", "want.h", "launcher.h", "svc.h")
TAGGED_HEADERS = [FW_INC / h for h in REQUIRED] + [
    FND_INC / "fnd_ability.h",
    FND_INC / "fnd_app.h",
]

GNU_TOKENS = (r"\b__attribute__\b", r"\b__typeof__\b", r"\btypeof\b",
              r"\b__asm__\b", r"\b__inline__\b")


def strip_comments(text: str) -> str:
    """把注释替换成空格（保持长度，便于用同一下标回原文找前导注释）。"""
    def repl(m: re.Match) -> str:
        s = m.group(0)
        return "".join("\n" if ch == "\n" else " " for ch in s)
    text = re.sub(r"/\*.*?\*/", repl, text, flags=re.S)
    text = re.sub(r"//[^\n]*", lambda m: " " * len(m.group(0)), text)
    return text


def preceding_comment(text: str, pos: int) -> str:
    head = text[:pos].rstrip()
    if not head.endswith("*/"):
        return ""
    start = head.rfind("/*")
    return head[start:] if start >= 0 else ""


# 返回类型必须在同一行（[^;{}\n]*?），参数表可跨行；避免跨注释/空行误匹配
FUNC_RE = re.compile(
    r"(?m)^[ \t]*(?!typedef\b)(?!#)(?!extern\b)(?!struct\b)(?!enum\b)"
    r"([^;{}\n]*?)\b([A-Za-z_][A-Za-z0-9_]*)\s*\(([^;{}]*?)\)\s*;",
    re.S,
)
C_KEYWORDS = {"if", "while", "for", "switch", "return", "sizeof", "int", "void",
              "char", "const", "unsigned", "signed", "long", "short"}
TAG_RE = re.compile(r"@(pre|post|isr)\b")


def check_file(path: pathlib.Path, errs: list[str]) -> int:
    raw = path.read_text(encoding="utf-8")
    code = strip_comments(raw)
    rel = path.relative_to(ROOT).as_posix()

    if 'extern "C"' not in code:
        errs.append(f"{rel}: 缺 extern \"C\" 保护")

    for pat in GNU_TOKENS:
        if re.search(pat, code):
            errs.append(f"{rel}: 公共头出现 GNU 扩展（{pat}）")

    if re.search(r"struct\s+fnd_app_ctx\s*\{", code):
        errs.append(f"{rel}: 暴露了 fnd_app_ctx 结构体实体（应保持不透明）")

    n = 0
    for m in FUNC_RE.finditer(code):
        ret = m.group(1).strip()
        name = m.group(2)
        if not ret or "=" in ret or "(" in ret or name in C_KEYWORDS:
            continue
        n += 1
        comment = preceding_comment(raw, m.start())
        tags = {t.group(1) for t in TAG_RE.finditer(comment)}
        for need in ("pre", "post", "isr"):
            if need not in tags:
                errs.append(f"{rel}: 函数 {name} 缺 @{need} 标注")
    return n


def check_groups(errs: list[str]) -> tuple[int, int]:
    """V9-38：公共头 @ingroup 归属门禁。返回 (头数, 分组数)。"""
    headers = api_index.iter_public_headers()
    groups = set()
    for path, rel, _grp in headers:
        declared = api_index.declared_group(path)
        if not declared:
            errs.append(f"{rel}: 公共头缺少 @ingroup 分组标注（需映射到组件/子系统/常驻层）")
            continue
        if declared not in api_index.GROUP_DEFS:
            errs.append(f"{rel}: @ingroup {declared} 未在 GROUP_DEFS 登记（无法映射到组件/子系统）")
            continue
        groups.add(declared)
        want = api_index.classify_header(rel)
        if want is None:
            errs.append(f"{rel}: 不在分组映射表（api_index.classify_header）内 —— "
                        f"新公共头要登记归属，否则裁剪后索引不可用")
        elif declared != want:
            errs.append(f"{rel}: @ingroup {declared} 与路径归属 {want} 不一致"
                        f"（裁剪闭包按路径推导，贴错组会假装可用）")
    return len(headers), len(groups)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    if not FW_INC.is_dir():
        print("[check_api] framework/include 不存在", file=sys.stderr)
        return 2

    errs: list[str] = []
    for h in REQUIRED:
        if not (FW_INC / h).is_file():
            errs.append(f"缺少头文件 framework/include/{h}")

    fw_h = FW_INC / "framework.h"
    if fw_h.is_file():
        m = re.search(r"#define\s+FRAMEWORK_API_VERSION\s+(\d+)",
                      fw_h.read_text(encoding="utf-8"))
        if not m or m.group(1) != "1":
            errs.append("framework.h: FRAMEWORK_API_VERSION 缺失或不为 1")

    if (FND_INC / "fnd_app.h").is_file():
        if "typedef struct fnd_app_ctx fnd_app_ctx_t;" not in (FND_INC / "fnd_app.h").read_text(encoding="utf-8"):
            errs.append("fnd_app.h: 缺少不透明句柄 typedef struct fnd_app_ctx fnd_app_ctx_t;")

    total = 0
    for p in sorted(FW_INC.glob("*.h")):
        total += check_file(p, errs)
    for p in (FND_INC / "fnd_ability.h", FND_INC / "fnd_app.h"):
        if p.is_file():
            total += check_file(p, errs)

    n_headers, n_groups = check_groups(errs)

    if errs:
        for e in errs:
            print(f"[check_api] ✘ {e}")
        print(f"[check_api] {len(errs)} 处违规（扫描 {total} 个框架函数声明 / "
              f"{n_headers} 个公共头分组）")
        return 1

    if not args.quiet:
        print(f"[check_api] OK：{len(REQUIRED)} 个框架头齐全 · {total} 个声明 @pre/@post/@isr 齐全 · "
              f"extern \"C\" / 不透明 / 无 GNU 扩展均通过 · "
              f"{n_headers} 个公共头 @ingroup 归属齐全（{n_groups} 组）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
