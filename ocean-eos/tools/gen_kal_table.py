#!/usr/bin/env python3
"""
gen_kal_table.py —— 从 kal_*.h 的契约注释机械生成「函数 | 前置 | 后置 | ISR 安全」四列对照表

为什么要脚本生成（V6-1）：
  62 个声明的 @pre/@post/@isr 已经逐个写进头文件注释里，那是**唯一来源**。
  如果在 03 文档里手抄一份表格，第二次改注释时必然不同步 —— 而不同步的契约表
  比没有更糟：它让人以为"文档说了"，实际实现不是那样。

用法：
  python3 tools/gen_kal_table.py            # 打印 markdown 表格到 stdout
  python3 tools/gen_kal_table.py --check    # 只校验：每个声明都有 @pre/@post/@isr，缺则退出 1
  python3 tools/gen_kal_table.py --write    # 把表格写回 03 文档的锚点之间

锚点（--write 用）：
  <!-- KAL-TABLE:BEGIN --> ... <!-- KAL-TABLE:END -->
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent           # ocean-eos/
REPO = ROOT.parent                                      # 仓库根
KAL = ROOT / "kernel" / "kal" / "include"
DOC = REPO / "docs" / "architecture" / "03-内核层-RTOS统一层OSAL.md"

# 按能力域顺序列出，表格按这个顺序分组
DOMAINS = [
    ("kal_caps.h", "启动 / 版本 / 能力"),
    ("kal_thread.h", "线程"),
    ("kal_sync.h", "互斥量 / 信号量 / 事件 / 临界区 / 原子"),
    ("kal_ipc.h", "消息队列 / 固定块内存池"),
    ("kal_time.h", "定时器 / 工作队列 / 时间 / 断言"),
    ("kal_error.h", "错误码"),
    ("kal_diag.h", "诊断：backtrace（与 RTOS 无关）"),
]

# 返回类型 + 函数名 + 参数，直到 ';'
DECL_RE = re.compile(
    r"^((?:const\s+char\s*\*|int|void|uint8_t|uint32_t|uint64_t|uintptr_t|osal_\w+_t)\s+"
    r"(osal_\w+|app_\w+)\s*\([^;]*\))\s*;",
    re.M | re.S,
)


def strip_block(block: str) -> str:
    """去掉注释块每行开头的 `* ` 装饰。"""
    body = re.sub(r"^\s*/\*+", "", block.strip())
    body = re.sub(r"\*+/\s*$", "", body)
    return re.sub(r"^\s*\*\s?", "", body, flags=re.M)


def extract_tags(block: str) -> dict[str, str]:
    """抽 @pre / @post / @isr 段，跨行合并成一行。"""
    text = strip_block(block)
    tags: dict[str, str] = {}
    for m in re.finditer(r"@(pre|post|isr)\s+(.*?)(?=@(?:pre|post|isr)\b|$)", text, re.S):
        tags[m.group(1)] = " ".join(m.group(2).split())
    return tags


def preceding_comment(text: str, pos: int) -> str:
    """取声明位置之前最近的注释块（中间只允许空白）。"""
    head = text[:pos].rstrip()
    if not head.endswith("*/"):
        return ""
    start = head.rfind("/*")
    return head[start:] if start >= 0 else ""


def parse_file(path: Path) -> list[tuple[str, dict[str, str]]]:
    text = path.read_text(encoding="utf-8")
    out: list[tuple[str, dict[str, str]]] = []
    for m in DECL_RE.finditer(text):
        name = m.group(2)
        out.append((name, extract_tags(preceding_comment(text, m.start()))))
    return out


def cell(value: str) -> str:
    """表格单元格：转义竖线，空值给破折号。"""
    v = (value or "—").replace("|", "\\|")
    return v if v else "—"


def build_markdown() -> tuple[str, int, list[str]]:
    lines: list[str] = []
    total = 0
    missing: list[str] = []

    for fname, title in DOMAINS:
        path = KAL / fname
        if not path.exists():
            missing.append(f"{fname}: 文件不存在")
            continue
        decls = parse_file(path)
        if not decls:
            continue
        lines.append(f"\n### {title}（`{fname}`，{len(decls)} 个声明）\n")
        lines.append("| 函数 | 前置条件 | 后置条件 | ISR 安全 |")
        lines.append("| --- | --- | --- | --- |")
        for name, tags in decls:
            total += 1
            if "pre" not in tags:
                missing.append(f"{fname}: {name} 缺 @pre")
            if "post" not in tags:
                missing.append(f"{fname}: {name} 缺 @post")
            if "isr" not in tags:
                missing.append(f"{fname}: {name} 缺 @isr")
            lines.append(
                f"| `{name}` | {cell(tags.get('pre', ''))} | "
                f"{cell(tags.get('post', ''))} | {cell(tags.get('isr', ''))} |"
            )

    return "\n".join(lines), total, missing


def write_doc(table: str) -> int:
    begin, end = "<!-- KAL-TABLE:BEGIN -->", "<!-- KAL-TABLE:END -->"
    if not DOC.exists():
        print(f"[kal-table] 缺文档：{DOC}", file=sys.stderr)
        return 2
    text = DOC.read_text(encoding="utf-8")
    if begin not in text or end not in text:
        print(f"[kal-table] 文档缺锚点 {begin} / {end}，请先加锚点", file=sys.stderr)
        return 2
    head, rest = text.split(begin, 1)
    _, tail = rest.split(end, 1)
    merged = f"{head}{begin}\n{table}\n{end}{tail}"
    DOC.write_text(merged, encoding="utf-8")
    return 0


def main() -> int:
    table, total, missing = build_markdown()

    if "--check" in sys.argv:
        if missing:
            print(f"[kal-table] {total} 个声明，{len(missing)} 处缺标注：")
            for m in missing:
                print(f"  - {m}")
            return 1
        print(f"[kal-table] {total} 个声明，@pre/@post/@isr 全部齐全")
        return 0

    if "--write" in sys.argv:
        if missing:
            print("[kal-table] 先补齐标注再 --write：", file=sys.stderr)
            for m in missing:
                print(f"  - {m}", file=sys.stderr)
            return 1
        rc = write_doc(table)
        if rc == 0:
            print(f"[kal-table] 已写入 {DOC.name}（{total} 个声明）")
        return rc

    print(table)
    if missing:
        print(f"\n<!-- {len(missing)} 处缺标注 -->", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
