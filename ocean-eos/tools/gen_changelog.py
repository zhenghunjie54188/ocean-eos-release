#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_changelog.py —— 由提交生成 CHANGELOG（V0.9 / V9-17 / V9-18）

规则（Keep a Changelog 风格）：`type` 映射到分组——
  feat → 新增 · fix → 修复 · perf → 性能 · refactor → 重构 · docs → 文档
  test → 测试 · build / ci / chore → 构建与其他 · release → 发布
只收基线（tools/commit_baseline.txt）之后合规的 `type(scope): subject` 提交；
`Revert ...` 与 `Merge ...` 跳过。输出由人工审校后入库（`--write` 写 CHANGELOG.md）。

用法：
  python3 tools/gen_changelog.py                # 打印到 stdout
  python3 tools/gen_changelog.py --write        # 覆盖写 CHANGELOG.md
  python3 tools/gen_changelog.py --range A..B
退出码：0 成功；2 缺 git / 基线
"""

from __future__ import annotations

import argparse
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
REPO = ROOT.parent
sys.path.insert(0, str(ROOT / "tools"))

from eoslib import version as verlib                             # noqa: E402
import check_commit                                              # noqa: E402

GROUPS = [
    ("新增", ("feat",)),
    ("修复", ("fix",)),
    ("性能", ("perf",)),
    ("重构", ("refactor",)),
    ("文档", ("docs",)),
    ("测试", ("test",)),
    ("构建与工具", ("build", "ci", "chore")),
    ("发布", ("release",)),
]
ORDER = {name: i for i, (name, _) in enumerate(GROUPS)}
TYPE_GROUP = {t: name for name, types in GROUPS for t in types}


def commits(rng: str) -> list[tuple[str, str]]:
    r = subprocess.run(["git", "-C", str(REPO), "log", "--reverse",
                        "--format=%H%x1f%s%x1e", rng], capture_output=True)
    if r.returncode != 0:
        raise SystemExit(f"git log {rng} 失败")
    out = []
    for rec in r.stdout.decode("utf-8", "replace").split("\x1e"):
        rec = rec.strip("\n")
        if "\x1f" not in rec:
            continue
        sha, subj = rec.split("\x1f", 1)
        out.append((sha.strip(), subj.strip()))
    return out


def render(rng: str) -> str:
    ver = verlib.read_version()
    buckets: dict[str, list[str]] = {}
    for sha, subj in commits(rng):
        m = check_commit.HEADER_RE.match(subj)
        if not m or check_commit.EXEMPT_RE.match(subj):
            continue
        typ, scope, bang, text = m.groups()
        grp = TYPE_GROUP.get(typ)
        if grp is None:
            continue
        mark = "!" if bang else ""
        buckets.setdefault(grp, []).append(f"- **{scope}{mark}**：{text}（`{sha[:7]}`）")

    lines = [
        "# 更新日志（CHANGELOG）",
        "",
        "本文件记录 OCEAN_eOS 面向使用者的重要变更。格式参考 Keep a Changelog，",
        "版本号遵循语义化版本、单源为仓库根 `VERSION`；详细验收见 `docs/releases/`。",
        "",
        f"## [未发布] — {ver}（开发中）",
        "",
    ]
    for name, _ in GROUPS:
        items = buckets.get(name)
        if not items:
            continue
        lines.append(f"### {name}")
        lines += items
        lines.append("")
    lines += [
        "> 生成方式：`python3 tools/gen_changelog.py --write`（由基线之后的提交生成，人工审校后提交）。",
        "",
    ]
    return "\n".join(lines)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--range", help="git 区间（默认 基线..HEAD）")
    ap.add_argument("--write", action="store_true")
    ap.add_argument("--check", action="store_true", help="核对已入库 CHANGELOG.md 存在/与提交生成结果一致")
    ap.add_argument("--strict", action="store_true", help="配合 --check：要求与生成结果逐字节一致（人工审校稿不满足）")
    args = ap.parse_args()
    rng = args.range
    if not rng:
        base = check_commit.baseline_commit()
        if not base:
            print("[changelog] 缺 commit_baseline.txt", file=sys.stderr)
            return 2
        rng = f"{base}..HEAD"
    text = render(rng)
    if args.check:
        cur = REPO / "CHANGELOG.md"
        if not cur.is_file():
            print("[changelog] ✘ 缺 CHANGELOG.md（先 --write）", file=sys.stderr)
            return 1
        disk = cur.read_text(encoding="utf-8").replace("\r\n", "\n")
        # 提交说明：入库的 CHANGELOG 是人工审校过的；一致性检查用 --strict 才算字节相等
        if args.strict and disk != text:
            print("[changelog] ✘ CHANGELOG.md 与提交生成不一致（跑 --write 刷新）", file=sys.stderr)
            return 1
        if not args.strict and not disk.strip():
            return 1
        print("[changelog] OK：CHANGELOG.md 存在（用 --strict 可做字节级一致性检查）")
        return 0
    if args.write:
        (REPO / "CHANGELOG.md").write_text(text, encoding="utf-8", newline="\n")
        print(f"[changelog] 已写 {REPO / 'CHANGELOG.md'}")
    else:
        print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
