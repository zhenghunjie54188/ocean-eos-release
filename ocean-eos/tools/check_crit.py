#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_crit.py —— 临界区最长路径审计（V0.8 收尾 / D-13）

为什么需要：
  KAL 的 osal_crit_enter/exit 在 FreeRTOS 上是全局关中断，临界区里每多一行
  都在直接拉高中断延迟。V0.8 登记的限制 D-13 说的就是「无最长临界区约束/度量」。
  这条门禁给出两件可量化的事：

    1. 度量：每处临界区的代码跨度（行数），列出最长的几处；
    2. 约束：临界区内不得出现阻塞 / 打印 / 延时 / 动态建线程类调用
       （C9：不得跨越阻塞调用；且关中断里 printf 会把串口发送变成最长路径）。

判读口径：
  - 跨度是**静态行数**，不是时间。它只用来找异常大的块，阈值默认 40 行；
    真耗时仍需上板用周期计数，属于后续性能基线的事。
  - 只审 .c 中的 osal_crit_enter … 首个 osal_crit_exit 区间；注释已剥离，
    不会把文档里提到的调用当成违规。

用法：
  python3 tools/check_crit.py            # 全量审，打印摘要与违规
  python3 tools/check_crit.py --quiet    # 只输出结论行
  python3 tools/check_crit.py --top 10   # 多列几处最长临界区
  python3 tools/check_crit.py --selftest # 自检：确认违规调用会被拦下

退出码：0 通过；1 有违规或超长；2 输入缺失。
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

SCAN_DIRS = ("foundation/src", "framework/src", "components", "apps", "driver", "kernel/rtos")
SKIP_PARTS = {"build", "third_party", ".git", ".cache", "cmake-build-debug"}

MAX_SPAN_DEFAULT = 40

# C9 明确禁止：阻塞、睡眠、建线程、延时；关中断里做这些会把中断延迟拉满
FORBIDDEN = (
    (r"\bosal_sem_wait\s*\(", "阻塞等待信号量"),
    (r"\bosal_mutex_lock\s*\(", "阻塞取互斥量"),
    (r"\bosal_queue_(?:get|put)\s*\(", "阻塞队列操作"),
    (r"\bosal_thread_(?:sleep_us|create_static|delete)\s*\(", "睡眠/线程操作"),
    (r"\bosal_timer_(?:start|stop|delete)\s*\(", "定时器操作"),
    (r"\bfnd_sleep_ms\s*\(", "睡眠"),
    (r"\bfnd_task_spawn\s*\(", "建任务"),
    (r"\b(?:fnd_printf|printf|vprintf|snprintf|vsnprintf|puts)\s*\(", "打印（串口输出会拉长关中断）"),
    (r"\bhdf_(?:mdelay|udelay)\s*\(", "延时"),
    (r"\bfnd_flash_\w*\s*\(", "Flash 操作"),
)
FORBIDDEN_RE = [(re.compile(p), why) for p, why in FORBIDDEN]

ENTER_RE = re.compile(r"\bosal_crit_enter\s*\(")
EXIT_RE = re.compile(r"\bosal_crit_exit\s*\(")


def strip_comments(text: str) -> str:
    """把注释替换成等长空白（保留换行与下标）。"""
    def repl(m: re.Match) -> str:
        s = m.group(0)
        return "".join("\n" if ch == "\n" else " " for ch in s)
    text = re.sub(r"/\*.*?\*/", repl, text, flags=re.S)
    text = re.sub(r"//[^\n]*", lambda m: " " * len(m.group(0)), text)
    return text


def brace_depths(code: str) -> list[int]:
    """返回每个字符位置的块花括号深度（只数 { }，忽略字符串/字符字面量）。"""
    n = len(code)
    out = [0] * n
    depth = 0
    i = 0
    in_str = False
    in_chr = False
    esc = False
    while i < n:
        c = code[i]
        if in_str:
            if esc:
                esc = False
            elif c == "\\":
                esc = True
            elif c == '"':
                in_str = False
        elif in_chr:
            if esc:
                esc = False
            elif c == "\\":
                esc = True
            elif c == "'":
                in_chr = False
        else:
            if c == '"':
                in_str = True
            elif c == "'":
                in_chr = True
            elif c == "{":
                depth += 1
            elif c == "}":
                if depth > 0:
                    depth -= 1
        out[i] = depth
        i += 1
    return out


def line_of(text: str, pos: int) -> int:
    return text.count("\n", 0, pos) + 1


def analyze_text(rel: str, raw: str) -> list[dict]:
    code = strip_comments(raw)
    depths = brace_depths(code)
    hits: list[dict] = []
    start = 0
    while True:
        m = ENTER_RE.search(code, start)
        if not m:
            break
        d = depths[m.start()]
        ex = None
        pos = m.end()
        while True:
            e = EXIT_RE.search(code, pos)
            if not e:
                break
            if depths[e.start()] == d:
                ex = e
                break
            pos = e.end()
        if ex is None:
            # 找不到配对 exit：本身就是问题（C9：必须配对）
            hits.append({
                "file": rel,
                "line": line_of(raw, m.start()),
                "span": 1,
                "end_line": line_of(raw, m.start()),
                "body": "",
                "unpaired": True,
            })
            start = m.end()
            continue
        l1 = line_of(raw, m.start())
        l2 = line_of(raw, ex.start())
        hits.append({
            "file": rel,
            "line": l1,
            "span": l2 - l1 + 1,
            "end_line": l2,
            "body": code[m.end():ex.start()],
            "unpaired": False,
        })
        start = ex.end()
    return hits


def iter_sources():
    for d in SCAN_DIRS:
        base = ROOT / d
        if not base.exists():
            continue
        for f in sorted(base.rglob("*.c")):
            parts = f.relative_to(ROOT).parts
            if any(p in SKIP_PARTS for p in parts):
                continue
            yield f, f.relative_to(ROOT).as_posix()


_QUIET = False


def scan(max_span: int, top: int) -> int:
    all_hits: list[dict] = []
    violations: list[str] = []
    nfiles = 0

    for f, rel in iter_sources():
        nfiles += 1
        raw = f.read_text(encoding="utf-8", errors="replace")
        for h in analyze_text(rel, raw):
            all_hits.append(h)
            if h["unpaired"]:
                violations.append(
                    f"{h['file']}:{h['line']}: osal_crit_enter 找不到配对的 osal_crit_exit")
                continue
            if h["span"] > max_span:
                violations.append(
                    f"{h['file']}:{h['line']}: 临界区跨 {h['span']} 行 > 阈值 {max_span}"
                    f"（至第 {h['end_line']} 行）")
            for rex, why in FORBIDDEN_RE:
                for m in rex.finditer(h["body"]):
                    off = h["body"].count("\n", 0, m.start())
                    violations.append(
                        f"{h['file']}:{h['line'] + off}: 临界区内出现 {why}：{m.group(0)}")

    all_hits.sort(key=lambda x: (-x["span"], x["file"], x["line"]))
    longest = all_hits[0] if all_hits else None

    if not violations:
        extra = ""
        if longest:
            extra = f" · 最长 {longest['span']} 行（{longest['file']}:{longest['line']}）"
        print(f"[crit] OK：{nfiles} 个文件 / {len(all_hits)} 处临界区 · "
              f"无阻塞调用、无跨越阈值（≤{max_span} 行）{extra}")
    else:
        print(f"[crit] 共 {len(violations)} 处问题（扫描 {nfiles} 个文件 / "
              f"{len(all_hits)} 处临界区）：")
        for v in violations[:40]:
            print(f"  - {v}")
        if len(violations) > 40:
            print(f"  ... 其余 {len(violations) - 40} 条略")

    if top > 0 and all_hits and not _QUIET:
        print(f"  最长临界区（前 {min(top, len(all_hits))}）：")
        for h in all_hits[:top]:
            print(f"    {h['span']:3d} 行  {h['file']}:{h['line']}")

    return 0 if not violations else 1


def selftest() -> int:
    cases = [
        ("// osal_crit_enter(); printf(\"x\");\nint x;\n",
         0, "注释里的调用不该误报"),
        ("void f(void) {\n  osal_crit_key_t k = osal_crit_enter();\n"
         "  g_a = 1;\n  osal_crit_exit(k);\n}\n",
         0, "短临界区应通过"),
        ("void f(void) {\n  osal_crit_key_t k = osal_crit_enter();\n"
         "  fnd_printf(\"x\\n\");\n  osal_crit_exit(k);\n}\n",
         1, "临界区里的打印应被拦"),
        ("void f(void) {\n  osal_crit_key_t k = osal_crit_enter();\n"
         "  osal_sem_wait(s, 0);\n  osal_crit_exit(k);\n}\n",
         1, "临界区里的阻塞调用应被拦"),
        ("void f(void) {\n  osal_crit_key_t k = osal_crit_enter();\n  return;\n}\n",
         1, "enter/exit 不配对应被拦"),
    ]
    fails = 0
    for src, want, desc in cases:
        hits = analyze_text("selftest.c", src)
        bad = 0
        for h in hits:
            if h["unpaired"]:
                bad += 1
                continue
            for rex, _ in FORBIDDEN_RE:
                bad += len(rex.findall(h["body"]))
        got = 1 if bad else 0
        ok = (got == want)
        if not ok:
            fails += 1
        print(f"  [{'PASS' if ok else 'FAIL'}] {desc}（got={got} want={want}）")
    print(f"[crit] selftest {'通过' if fails == 0 else '失败'}（{len(cases) - fails}/{len(cases)}）")
    return 0 if fails == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true", help="只输出结论行")
    ap.add_argument("--top", type=int, default=5, help="打印最长临界区前 N 处（默认 5）")
    ap.add_argument("--max-span", type=int, default=MAX_SPAN_DEFAULT,
                    help=f"单处临界区最大行数（默认 {MAX_SPAN_DEFAULT}）")
    ap.add_argument("--selftest", action="store_true", help="自检违规判据")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    global _QUIET
    _QUIET = args.quiet
    rc = scan(args.max_span, args.top)
    return rc


if __name__ == "__main__":
    sys.exit(main())
