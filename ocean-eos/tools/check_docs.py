#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_docs.py —— 文档体系一致性门禁（V0.8 文档标准化）

检查项（与 docs/output/standards/04-文档体系规范.md §7 对应）：
  1. 全库 Markdown 相对链接目标存在（docs/ + 根 README.md）
  2. architecture/ 编号唯一、连续，且 H1 编号与文件名一致
  3. architecture/00-架构总览.md 的链接覆盖全部架构文档
  4. releases/ 与 proposals/ 的 00 索引覆盖本目录全部 V*.md
  5. 现行文档（architecture/ + output/developer/ + output/standards/）带四字段元信息头
     （类型 / 状态 / 适用版本 / 最后核对），状态值与日期格式合法
  6. 02/03 主文档反引号中的仓库路径引用存在（沿用 V0.6 高置信扫描）

历史文档（releases/proposals）只检查链接/索引，不强制元信息头、不改写历史路径。

用法：
  python3 tools/check_docs.py             # 全量检查
  python3 tools/check_docs.py --quiet     # 只输出结论
  python3 tools/check_docs.py --json      # JSON 输出
  python3 tools/check_docs.py --selftest  # 门禁自检（正例 + 反例）
退出码：0 通过；1 有失败；2 输入缺失。
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent      # ocean-eos/
DEFAULT_REPO = ROOT.parent                           # 仓库根（docs/ 在其下）

ALLOWED_STATUS = {"草案", "已批准", "现行", "已冻结", "历史快照", "已验收", "已废止"}
META_LABELS = ("类型", "状态", "适用版本", "最后核对")

PATH_RE = re.compile(r"`([^`]+)`")
FULL_PREFIXES = ("driver/", "kernel/", "foundation/", "components/", "board/",
                 "tools/", "tests/", "docs/", "ocean-eos/", "third_party/")
CODE_EXT = (".c", ".h", ".md", ".yaml", ".json", ".py", ".sh", ".txt")

LINK_RE = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")


def strip_code_blocks(text: str) -> str:
    """去掉围栏代码块（保留换行，便于定位，也避免把示例当真实链接）。"""
    out = []
    in_fence = False
    for line in text.splitlines(keepends=True):
        if line.lstrip().startswith("```"):
            in_fence = not in_fence
            out.append("\n")
            continue
        out.append("\n" if in_fence else line)
    return "".join(out)


def strip_inline_code(text: str) -> str:
    """去掉行内反引号内容：模板里的 `[…]()` 示例不是真实链接。"""
    return re.sub(r"`[^`\n]*`", " ", text)


def iter_docs(repo: Path):
    docs = repo / "docs"
    files = [repo / "README.md"] if (repo / "README.md").is_file() else []
    if docs.exists():
        files += sorted(docs.rglob("*.md"))
    return files


def check_links(repo: Path, issues: list[str], stats: dict) -> None:
    n_links = 0
    for f in iter_docs(repo):
        text = f.read_text(encoding="utf-8", errors="ignore")
        text = strip_inline_code(strip_code_blocks(text))
        relf = f.relative_to(repo).as_posix()
        for m in LINK_RE.finditer(text):
            target = m.group(1).strip()
            if target.startswith(("http://", "https://", "mailto:", "#")):
                continue
            path_part = target.split("#", 1)[0]
            if not path_part or "{" in path_part or "<" in path_part:
                continue
            path_part = path_part.replace("%20", " ")
            n_links += 1
            resolved = (f.parent / path_part).resolve()
            if not resolved.exists():
                issues.append(f"{relf}: 相对链接目标不存在：{target}")
    stats["links"] = n_links


def arch_files(repo: Path):
    d = repo / "docs" / "architecture"
    if not d.exists():
        return []
    return sorted(p for p in d.glob("*.md") if p.is_file())


def check_arch_numbering(repo: Path, issues: list[str], stats: dict) -> None:
    files = arch_files(repo)
    seen: dict[str, str] = {}
    for f in files:
        m = re.match(r"^(\d{2})-(.+)\.md$", f.name)
        if not m:
            issues.append(f"docs/architecture/{f.name}: 文件名不符合 NN-<中文短名>.md")
            continue
        num = m.group(1)
        if num in seen:
            issues.append(f"docs/architecture: 编号 {num} 重复（{seen[num]} / {f.name}）")
        seen[num] = f.name
        text = f.read_text(encoding="utf-8", errors="ignore")
        first = next((ln.strip() for ln in text.splitlines() if ln.strip()), "")
        mm = re.match(r"^#\s+(\d{2})\s*·", first)
        if not mm:
            issues.append(f"docs/architecture/{f.name}: H1 缺少「# NN ·」格式标题")
        elif mm.group(1) != num:
            issues.append(f"docs/architecture/{f.name}: 标题编号 {mm.group(1)} 与文件名编号 {num} 不一致")
    nums = sorted(int(x) for x in seen.keys())
    if nums:
        want = list(range(0, nums[-1] + 1))
        missing = sorted(set(want) - set(nums))
        if missing:
            issues.append("docs/architecture: 编号不连续，缺 " +
                          ", ".join(f"{n:02d}" for n in missing))
    stats["arch_docs"] = len(files)


def check_arch_index(repo: Path, issues: list[str]) -> None:
    d = repo / "docs" / "architecture"
    idx = d / "00-架构总览.md"
    if not idx.exists():
        issues.append("docs/architecture/00-架构总览.md: 缺少文档总览索引")
        return
    text = strip_inline_code(strip_code_blocks(idx.read_text(encoding="utf-8", errors="ignore")))
    linked = set()
    for m in LINK_RE.finditer(text):
        t = m.group(1).split("#", 1)[0].strip()
        if t.endswith(".md"):
            linked.add(t.split("/")[-1])
    for f in arch_files(repo):
        if f.name == idx.name:
            continue
        if f.name not in linked:
            issues.append(f"docs/architecture/00-架构总览.md: 未登记架构文档 {f.name}（§0.8 文档索引）")


def check_version_index(repo: Path, issues: list[str], stats: dict) -> None:
    for sub, idx_name in (("releases", "00-版本报告说明.md"),
                          ("proposals", "00-管理说明.md")):
        d = repo / "docs" / sub
        if not d.exists():
            continue
        idx = d / idx_name
        files = sorted(p.name for p in d.glob("V*.md"))
        stats[f"{sub}_docs"] = len(files)
        if not idx.exists():
            issues.append(f"docs/{sub}/{idx_name}: 缺少目录索引文件")
            continue
        text = idx.read_text(encoding="utf-8", errors="ignore")
        for name in files:
            if name not in text:
                issues.append(f"docs/{sub}/{idx_name}: 索引未登记 {name}")


def current_docs(repo: Path):
    out = []
    out += arch_files(repo)
    for sub in ("developer", "standards"):
        d = repo / "docs" / "output" / sub
        if d.exists():
            out += sorted(p for p in d.glob("*.md") if p.is_file())
    return out


def check_meta_headers(repo: Path, issues: list[str], stats: dict) -> None:
    n = 0
    for f in current_docs(repo):
        n += 1
        text = f.read_text(encoding="utf-8", errors="ignore")
        head = "\n".join(text.splitlines()[:20])
        rel = f.relative_to(repo).as_posix()
        vals: dict[str, str] = {}
        for label in META_LABELS:
            m = re.search(rf"^>?\s*-\s*{label}：(.+)$", head, re.M)
            if not m:
                issues.append(f"{rel}: 缺元信息头字段「{label}」")
            else:
                vals[label] = m.group(1).strip()
        if "状态" in vals and vals["状态"] not in ALLOWED_STATUS:
            issues.append(f"{rel}: 状态值非法「{vals['状态']}」")
        if "最后核对" in vals and not re.fullmatch(r"\d{4}-\d{2}-\d{2}", vals["最后核对"]):
            issues.append(f"{rel}: 最后核对日期应为 YYYY-MM-DD，实为「{vals['最后核对']}」")
    stats["meta_docs"] = n


def check_code_paths(repo: Path, issues: list[str], stats: dict) -> None:
    root = repo / "ocean-eos"
    if not root.exists():
        return
    docs = [repo / "docs" / "architecture" / "02-内核层-设备抽象层HDF.md",
            repo / "docs" / "architecture" / "03-内核层-RTOS统一层OSAL.md"]
    n = 0
    for doc in docs:
        if not doc.exists():
            continue
        text = strip_code_blocks(doc.read_text(encoding="utf-8", errors="ignore"))
        for m in PATH_RE.finditer(text):
            tok = m.group(1).strip().strip(".,;:")
            if not tok or tok.endswith("/") or "/" not in tok:
                continue
            if any(ch in tok for ch in "<>*? ") or "..." in tok:
                continue
            if not tok.endswith(CODE_EXT) or not tok.startswith(FULL_PREFIXES):
                continue
            n += 1
            if not ((repo / tok).exists() or (root / tok).exists()):
                issues.append(f"{doc.name}: 代码路径不存在：`{tok}`")
    stats["path_refs"] = n


def _section_after(text: str, keyword: str) -> str:
    """取含 keyword 的二级/三级标题到下一个标题之间的正文。"""
    out: list[str] = []
    on = False
    for ln in text.splitlines():
        if ln.startswith("## ") or ln.startswith("### "):
            if keyword in ln:
                on = True
                continue
            if on:
                break
        if on:
            out.append(ln)
    return "\n".join(out)


def _table_data_rows(block: str) -> list[list[str]]:
    rows: list[list[str]] = []
    for ln in block.splitlines():
        s = ln.strip()
        if not s.startswith("|"):
            continue
        cells = [c.strip() for c in s.strip("|").split("|")]
        if all((not c) or set(c) <= set("-: ") for c in cells):
            continue
        rows.append(cells)
    return rows


def check_reader_nav(repo: Path, issues: list[str], stats: dict) -> None:
    """V9-11：docs/README.md 按读者表每行有链接、链接存在；对外文档 2 跳内可达。"""
    readme = repo / "docs" / "README.md"
    if not readme.is_file():
        issues.append("docs/README.md: 缺少文档总入口（按读者导航）")
        return
    raw = readme.read_text(encoding="utf-8", errors="ignore")
    block = strip_inline_code(_section_after(raw, "按读者"))
    rows = 0
    depth: set[Path] = set()
    for cells in _table_data_rows(block):
        if cells[0] == "你是谁":
            continue
        rows += 1
        row_text = "|".join(cells)
        links = [m.group(1) for m in LINK_RE.finditer(row_text)]
        if not links:
            issues.append(f"docs/README.md: 按读者表某行无链接（{cells[0][:24]}）")
            continue
        for l in links:
            tgt = l.split("#", 1)[0].strip()
            if not tgt or "://" in tgt or tgt.startswith("mailto:"):
                continue
            p = (readme.parent / tgt).resolve()
            if not p.exists():
                issues.append(f"docs/README.md: 导航链接目标不存在：{l}")
                continue
            depth.add(p)
    if rows < 7:
        issues.append(f"docs/README.md: 按读者表仅 {rows} 行（需 ≥7 类读者）")
    # 2 跳：表内直接链接（1 跳）+ 这些文档里的链接（2 跳）
    reach = set(depth)
    for p in list(depth):
        if p.suffix != ".md" or not p.is_file():
            continue
        body = strip_inline_code(strip_code_blocks(p.read_text(encoding="utf-8", errors="ignore")))
        for m in LINK_RE.finditer(body):
            tgt = m.group(1).split("#", 1)[0].strip()
            if not tgt or "://" in tgt or tgt.startswith("mailto:"):
                continue
            reach.add((p.parent / tgt).resolve())
    need: list[Path] = []
    for sub in ("developer", "user", "standards"):
        d = repo / "docs" / "output" / sub
        if d.is_dir():
            need += [x.resolve() for x in sorted(d.glob("*.md"))]
    for p in need:
        if p not in reach:
            try:
                rel = p.relative_to(repo.resolve()).as_posix()
            except ValueError:
                rel = str(p)
            issues.append(f"docs/README.md: 文档未在 2 跳内可达：{rel}")
    stats["reader_rows"] = rows


def check_gbt_mapping(repo: Path, issues: list[str], stats: dict) -> None:
    """V9-12：04-文档体系规范 §9 的 GB/T 8567 映射表——路径存在、不适用给理由。"""
    spec = repo / "docs" / "output" / "standards" / "04-文档体系规范.md"
    if not spec.is_file():
        issues.append("docs/output/standards/04-文档体系规范.md: 缺 GB/T 8567 映射所在文档")
        return
    raw = spec.read_text(encoding="utf-8", errors="ignore")
    block = _section_after(raw, "GB/T 8567")
    if not block.strip():
        issues.append("04-文档体系规范.md: 缺少 GB/T 8567 映射小节")
        return
    rows = mapped = 0
    for cells in _table_data_rows(block):
        if "文档种类" in cells[0]:
            continue
        if len(cells) < 3:
            issues.append(f"04-文档体系规范.md: GB/T 映射表行列数不足：{'|'.join(cells)[:40]}")
            continue
        rows += 1
        doc_col, note = cells[1], cells[2]
        paths = [x.strip() for x in re.findall(r"`([^`]+)`", doc_col)]
        if paths:
            for tok in paths:
                p = repo / tok.rstrip("/")
                if not p.exists():
                    issues.append(f"04-文档体系规范.md: GB/T 映射引用不存在的路径：`{tok}`")
            mapped += 1
        elif "不适用" in note:
            reason = note.replace("不适用", "").strip("：: ")
            if len(reason) < 4:
                issues.append(f"04-文档体系规范.md: GB/T 映射不适用项缺理由（{cells[0]}）")
        else:
            issues.append(f"04-文档体系规范.md: GB/T 映射项缺落点（{cells[0]}）")
    if rows < 8:
        issues.append(f"04-文档体系规范.md: GB/T 8567 映射表仅 {rows} 行（需 ≥8）")
    if mapped < 5:
        issues.append(f"04-文档体系规范.md: GB/T 8567 映射仅 {mapped} 行落到真实文档（需 ≥5）")
    stats["gbt_rows"] = rows


def check_no_placeholders(repo: Path, issues: list[str], stats: dict) -> None:
    """V9-13：docs/README.md 与 docs/output/** 不得出现占位词「待建」。"""
    targets: list[Path] = []
    rm = repo / "docs" / "README.md"
    if rm.is_file():
        targets.append(rm)
    outd = repo / "docs" / "output"
    if outd.is_dir():
        targets += sorted(outd.rglob("*.md"))
    for f in targets:
        text = f.read_text(encoding="utf-8", errors="ignore")
        if "待建" in text:
            rel = f.relative_to(repo).as_posix()
            issues.append(f"{rel}: 出现占位词（文档清单不留占位行）")
    stats["placeholder_checked"] = len(targets)


def run_checks(repo: Path) -> tuple[list[str], dict]:
    issues: list[str] = []
    stats: dict = {}
    check_links(repo, issues, stats)
    check_arch_numbering(repo, issues, stats)
    check_arch_index(repo, issues)
    check_version_index(repo, issues, stats)
    check_meta_headers(repo, issues, stats)
    check_code_paths(repo, issues, stats)
    check_reader_nav(repo, issues, stats)
    check_gbt_mapping(repo, issues, stats)
    check_no_placeholders(repo, issues, stats)
    return issues, stats


def selftest() -> int:
    with tempfile.TemporaryDirectory(prefix="eos_docs_") as td:
        repo = Path(td)
        for sub in ("architecture", "releases", "proposals",
                    "output/developer", "output/standards", "output/user"):
            (repo / "docs" / sub).mkdir(parents=True)
        (repo / "ocean-eos").mkdir()

        header = ("> **文档信息**\n"
                  "> - 类型：架构设计\n"
                  "> - 状态：现行\n"
                  "> - 适用版本：V0.9+\n"
                  "> - 最后核对：2026-12-18\n\n")
        spec_hdr = header.replace("类型：架构设计", "类型：规范")
        dev_hdr = header.replace("类型：架构设计", "类型：开发指南")

        (repo / "README.md").write_text("# Demo\n\n[docs](docs/README.md)\n", encoding="utf-8")
        (repo / "docs" / "README.md").write_text(
            "# 文档总入口\n\n"
            "## 2. 按读者选择阅读路径\n\n"
            "| 你是谁 | 从这里开始 |\n|---|---|\n"
            "| 新人 | [开发指南](output/developer/01-指南.md) |\n"
            "| 二次开发 | [移植](output/developer/02-移植.md) |\n"
            "| 使用者 | [手册](output/user/01-手册.md) |\n"
            "| 规范 | [规范](output/standards/01-规范.md) |\n"
            "| 写文档 | [体系](output/standards/04-文档体系规范.md) |\n"
            "| 验收 | [体系](output/standards/04-文档体系规范.md) |\n"
            "| 决策 | [移植](output/developer/02-移植.md) |\n\n"
            "## 3. 其他\n\n正文\n", encoding="utf-8")
        (repo / "docs" / "architecture" / "00-架构总览.md").write_text(
            "# 00 · 总览\n\n" + header + "[01-设计.md](01-设计.md)\n", encoding="utf-8")
        (repo / "docs" / "architecture" / "01-设计.md").write_text(
            "# 01 · 设计\n\n" + header + "正文\n", encoding="utf-8")
        (repo / "docs" / "output" / "developer" / "01-指南.md").write_text(
            "# 01 · 指南\n\n" + dev_hdr + "正文\n", encoding="utf-8")
        (repo / "docs" / "output" / "developer" / "02-移植.md").write_text(
            "# 02 · 移植\n\n" + dev_hdr + "正文\n", encoding="utf-8")
        (repo / "docs" / "output" / "user" / "01-手册.md").write_text(
            "# 01 · 手册\n\n正文\n", encoding="utf-8")
        (repo / "docs" / "output" / "standards" / "01-规范.md").write_text(
            "# 01 · 规范\n\n" + spec_hdr + "正文\n", encoding="utf-8")
        gbt = (
            "\n## 9. GB/T 8567-2006 文档类型映射\n\n"
            "| GB/T 8567 文档种类 | 本仓落点 | 说明 |\n|---|---|---|\n"
            "| 可行性分析报告 | `docs/output/developer/01-指南.md` | x |\n"
            "| 项目开发计划 | `docs/output/developer/02-移植.md` | x |\n"
            "| 软件需求规格说明 | `docs/output/standards/01-规范.md` | x |\n"
            "| 用户手册 | `docs/output/user/01-手册.md` | x |\n"
            "| 测试报告 | `docs/output/developer/01-指南.md` | x |\n"
            "| 数据库设计说明 | — | 不适用：无数据库 |\n"
            "| 操作手册 | — | 不适用：无运维操作面 |\n"
            "| 软件质量保证计划 | `docs/output/standards/01-规范.md` | x |\n")
        (repo / "docs" / "output" / "standards" / "04-文档体系规范.md").write_text(
            "# 04 · 文档体系规范\n\n" + spec_hdr + "正文\n" + gbt, encoding="utf-8")
        (repo / "docs" / "releases" / "00-版本报告说明.md").write_text(
            "# 版本报告\n\n[V0.1.0.0](V0.1.0.0-交付报告.md)\n", encoding="utf-8")
        (repo / "docs" / "releases" / "V0.1.0.0-交付报告.md").write_text("# V0.1.0.0\n", encoding="utf-8")
        (repo / "docs" / "proposals" / "00-管理说明.md").write_text(
            "# 管理说明\n\n[V0.1.0.0](V0.1.0.0-立项报告.md)\n", encoding="utf-8")
        (repo / "docs" / "proposals" / "V0.1.0.0-立项报告.md").write_text("# V0.1.0.0\n", encoding="utf-8")

        good, _ = run_checks(repo)
        print(f"  {'PASS' if not good else 'FAIL'} 正例无问题（问题 {len(good)}）" +
              ("" if not good else f" → {good[:3]}"))

        # 反例：原有五类 + V0.9 新增三类（导航不可达 / 国标映射死路径 / 占位词）
        (repo / "docs" / "architecture" / "01-重复.md").write_text("# 01 · 重复\n\n" + header, encoding="utf-8")
        (repo / "docs" / "architecture" / "00-架构总览.md").write_text(
            "# 00 · 总览\n\n" + header + "[死链](nope.md)\n", encoding="utf-8")
        (repo / "docs" / "output" / "developer" / "01-指南.md").write_text("# 01 · 指南\n\n正文\n", encoding="utf-8")
        (repo / "docs" / "releases" / "V0.2.0.0-交付报告.md").write_text("# V0.2\n", encoding="utf-8")
        (repo / "docs" / "output" / "developer" / "03-孤儿.md").write_text(
            "# 03 · 孤儿\n\n" + dev_hdr + "正文\n", encoding="utf-8")
        (repo / "docs" / "output" / "standards" / "04-文档体系规范.md").write_text(
            "# 04 · 文档体系规范\n\n" + spec_hdr + "正文\n" + gbt +
            "| 测试报告 | `docs/output/developer/99-不存在.md` | x |\n", encoding="utf-8")
        (repo / "docs" / "output" / "developer" / "02-移植.md").write_text(
            "# 02 · 移植\n\n" + dev_hdr + "正文\n\n待建清单\n", encoding="utf-8")
        bad, _ = run_checks(repo)
        joined = "\n".join(bad)
        checks = {
            "编号重复被拦": "编号 01 重复" in joined,
            "架构索引漏登记被拦": "未登记架构文档" in joined,
            "元信息头缺失被拦": "缺元信息头字段" in joined,
            "死链被拦": "相对链接目标不存在" in joined,
            "版本索引漏登记被拦": "索引未登记 V0.2.0.0-交付报告.md" in joined,
            "导航不可达被拦": "未在 2 跳内可达：docs/output/developer/03-孤儿.md" in joined,
            "国标映射死路径被拦": "GB/T 映射引用不存在的路径" in joined,
            "占位词被拦": "出现占位词" in joined,
        }
        ok = (len(good) == 0)
        for k, v in checks.items():
            print(f"  {'PASS' if v else 'FAIL'} {k}")
            ok = ok and v
        print(f"[check_docs] selftest {'通过' if ok else '失败'}（正例 + {len(checks)} 条反例）")
        return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--repo", default=str(DEFAULT_REPO), help="仓库根（默认自动定位）")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    repo = Path(args.repo).resolve()
    if not (repo / "docs").is_dir():
        print(f"[check_docs] 找不到 docs/：{repo}")
        return 2
    issues, stats = run_checks(repo)

    if args.json:
        print(json.dumps({"issues": issues, "stats": stats}, ensure_ascii=False, indent=2))
    elif not args.quiet:
        print(f"[check_docs] 扫描 {stats.get('arch_docs', 0)} 篇架构 / "
              f"{stats.get('releases_docs', 0)} 份交付 / {stats.get('proposals_docs', 0)} 份提案 / "
              f"{stats.get('links', 0)} 条相对链接 / {stats.get('meta_docs', 0)} 篇需元信息头文档")
        if issues:
            for it in issues:
                print(f"[check_docs] 问题：{it}")
        else:
            print("[check_docs] 通过：链接 / 架构编号与索引 / 版本索引 / 元信息头 / 02·03 代码路径 / "
                  "读者导航(2 跳) / GB/T 8567 映射 / 无占位行")

    if issues:
        print(f"[check_docs] {len(issues)} 处问题")
        return 1
    if args.quiet:
        print("[check_docs] 文档体系一致性检查通过")
    return 0


if __name__ == "__main__":
    sys.exit(main())
