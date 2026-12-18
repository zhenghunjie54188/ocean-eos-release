#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_commit.py —— 提交信息规范门禁（V0.9 / V9-17）

规则（docs/output/standards/05-Git提交规范.md §2）：
  1. 标题：`<type>(<scope>): <subject>`，允许 `!` 标破坏性变更：`feat(api)!: ...`
  2. type ∈ {feat, fix, perf, refactor, docs, test, build, ci, chore, release}
  3. scope 必填：小写字母/数字/`-`/`_`（模块、批次或判据代号）
  4. subject 1..72 字符，不以句号结尾，首字符非空白
  5. 含 `!` 视为破坏性变更 → 正文必须有 `BREAKING CHANGE:` footer（立项 §5.2）
  6. 豁免：`Merge ...`、`Revert "..."`、`fixup! ...`、`squash! ...`

范围：默认从 `tools/commit_baseline.txt` 记录的基线提交（V0.9 立项定稿）到 HEAD；
历史提交不改写（立项 §12），只对基线之后的新提交强制。

用法：
  python3 tools/check_commit.py                       # 基线..HEAD
  python3 tools/check_commit.py --range A..B          # 指定区间
  python3 tools/check_commit.py --message-file FILE   # 检查单条提交信息（可用于 commit-msg 钩子）
  python3 tools/check_commit.py --selftest            # 规则自检（正例 + 反例）
  python3 tools/check_commit.py --quiet
退出码：0 通过 / 1 有违规 / 2 前提缺失
"""

from __future__ import annotations

import argparse
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent   # ocean-eos/
REPO = ROOT.parent                                       # 仓库根
BASELINE_FILE = ROOT / "tools" / "commit_baseline.txt"

TYPES = ("feat", "fix", "perf", "refactor", "docs", "test", "build", "ci", "chore", "release")
HEADER_RE = re.compile(r"^([a-z]+)\(([a-z0-9][a-z0-9_/-]*)\)(!?): (.+)$")
EXEMPT_RE = re.compile(r"^(Merge |Revert \"|fixup! |squash! |amend! )")
MAX_SUBJECT = 72
MAX_HEADER = 100


def check_message(text: str) -> list[str]:
    """返回问题列表（空 = 合规）。只检查标题 + 破坏性标记，正文不卡行长。"""
    msg = text.replace("\r\n", "\n").strip("\n")
    if not msg.strip():
        return ["提交信息为空"]
    lines = msg.split("\n")
    header = lines[0]
    if EXEMPT_RE.match(header):
        return []
    errs: list[str] = []
    m = HEADER_RE.match(header)
    if not m:
        errs.append(f"标题不符合 `type(scope): subject`：{header!r}")
        return errs
    typ, scope, bang, subject = m.groups()
    if typ not in TYPES:
        errs.append(f"未知 type `{typ}`（允许：{'/'.join(TYPES)}）")
    if len(subject) < 1:
        errs.append("subject 为空")
    if len(subject) > MAX_SUBJECT:
        errs.append(f"subject 过长（{len(subject)} > {MAX_SUBJECT} 字符）")
    if subject != subject.strip():
        errs.append("subject 首尾有空白")
    if subject.rstrip().endswith((".", "。", "；", ";")):
        errs.append("subject 不应以句号/分号结尾")
    if len(header) > MAX_HEADER:
        errs.append(f"标题总长 {len(header)} > {MAX_HEADER} 字符")

    body = "\n".join(lines[1:])
    has_footer = re.search(r"^BREAKING[ -]CHANGE:\s*\S", body, re.M) is not None
    if bang and not has_footer:
        errs.append("标题带 `!` 但正文缺 `BREAKING CHANGE:` footer")
    if has_footer and not bang:
        errs.append("正文有 `BREAKING CHANGE:` 但标题未标 `!`（应写 `type(scope)!:`）")
    return errs


def baseline_commit() -> str | None:
    if not BASELINE_FILE.is_file():
        return None
    for line in BASELINE_FILE.read_text(encoding="utf-8").splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            return line.split()[0]
    return None


def git(args: list[str]) -> tuple[int, str]:
    try:
        r = subprocess.run(["git", "-C", str(REPO)] + args, capture_output=True)
    except OSError as e:
        return 2, str(e)
    return r.returncode, r.stdout.decode("utf-8", errors="replace")


def commits_in_range(rng: str) -> tuple[list[tuple[str, str]], str | None]:
    rc, out = git(["log", "--format=%H%x1f%B%x1e", rng])
    if rc != 0:
        return [], f"git log {rng} 失败（rc={rc}）"
    items = []
    for rec in out.split("\x1e"):
        rec = rec.strip("\n")
        if not rec.strip():
            continue
        if "\x1f" not in rec:
            continue
        sha, body = rec.split("\x1f", 1)
        items.append((sha.strip(), body))
    return items, None


def selftest() -> int:
    good = [
        "feat(trim): 新增四页裁剪 TUI",
        "fix(kal): 修 tick 抖动（V0.9 / V9-4）",
        "chore(tools): perf_baseline.sh 补可执行位",
        "feat(api)!: 冻结 eos.h 聚合入口\n\nBREAKING CHANGE: 移除 fnd_legacy_* 旧入口",
        "Merge branch 'dev' into main",
        'Revert "feat(trim): x"',
    ]
    bad = [
        "update code",
        "feat: 缺 scope",
        "Feat(trim): 大写 type",
        "unknown(trim): 未知 type",
        "feat(Trim): 大写 scope",
        "feat(trim): 以句号结尾.",
        "feat(trim): " + "长" * 80,
        "feat(trim)!: 破坏性变更缺 footer",
        "feat(trim): 正文有破坏性 footer\n\nBREAKING CHANGE: x",
    ]
    fails = 0
    for m in good:
        e = check_message(m)
        print(f"  {'PASS' if not e else 'FAIL'} 正例：{m.splitlines()[0][:44]!r}" +
              (f" → {e}" if e else ""))
        fails += 1 if e else 0
    for m in bad:
        e = check_message(m)
        print(f"  {'PASS' if e else 'FAIL'} 反例：{m.splitlines()[0][:44]!r} → {len(e)} 项")
        fails += 0 if e else 1
    print(f"[check_commit] selftest {'PASS' if fails == 0 else 'FAIL'}"
          f"（正例 {len(good)} / 反例 {len(bad)}）")
    return 0 if fails == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--range", help="git 区间（默认 基线..HEAD）")
    ap.add_argument("--message-file", help="只检查一个提交信息文件")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    if args.message_file:
        p = pathlib.Path(args.message_file)
        if not p.is_file():
            print(f"[commit] 读不到 {p}", file=sys.stderr)
            return 2
        errs = check_message(p.read_text(encoding="utf-8", errors="replace"))
        for e in errs:
            print(f"[commit] ✘ {e}")
        return 1 if errs else 0

    rng = args.range
    if not rng:
        base = baseline_commit()
        if not base:
            print(f"[commit] 缺基线文件 {BASELINE_FILE}", file=sys.stderr)
            return 2
        rc, _ = git(["cat-file", "-e", base + "^{commit}"])
        if rc != 0:
            print(f"[commit] 基线提交 {base[:10]} 不在本仓库历史中（浅克隆？）"
                  f"—— 跳过提交信息检查（用 --range 指定区间）", file=sys.stderr)
            return 0
        rng = f"{base}..HEAD"

    items, err = commits_in_range(rng)
    if err:
        print(f"[commit] ✘ {err}", file=sys.stderr)
        return 2
    total = 0
    bad = 0
    for sha, body in items:
        total += 1
        errs = check_message(body)
        if errs:
            bad += 1
            print(f"[commit] ✘ {sha[:8]} {body.splitlines()[0][:60]}")
            for e in errs:
                print(f"          - {e}")
    if bad:
        print(f"[commit] {bad}/{total} 条提交信息不合规（规范见 docs/output/standards/05-Git提交规范.md）")
        return 1
    if not args.quiet:
        print(f"[commit] OK：{rng} 共 {total} 条提交信息全部合规")
    return 0


if __name__ == "__main__":
    sys.exit(main())
