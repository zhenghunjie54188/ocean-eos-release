#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_release.py —— 发布包门禁（V0.9 / V9-19）

对 `tools/release.sh` 产出的 `dist/ocean-eos-<ver>.tar.gz`（或已解包目录）做六件事：
  A 清单一致：MANIFEST 可解析、sha256/size 逐条核过、无未登记文件、VERSION == 清单版本 == --expect
  B 必需文件：LICENSE / NOTICE / THIRD_PARTY.md / README.md / CHANGELOG.md / VERSION / docs/README.md
  C 无内部杂物：不得出现 docs/research、docs/proposals、docs/releases、docs/output/reports、
    docs/architecture、.git/、build/
  D 内容扫描：待办/待修标记（三种 ASCII 标记词；白名单 controller/_skeleton 模板与
    third_party 原样第三方源码）、硬编码绝对路径、私钥/口令字面量 —— 0 命中
  E 开源合规：复用 `tools/check_license.py --package <根>`（LICENSE/NOTICE/THIRD_PARTY 与第三方许可白名单）
  F 文档链接：包内 Markdown 相对链接要么存在，要么指向「仅源码仓」目录（proposals/releases/
    research/reports/architecture）
  G --build（可选，慢）：把包解到干净临时目录，独立跑 native 构建 + ctest -E exam_

用法：
  python3 tools/check_release.py --tar dist/ocean-eos-1.0.0.tar.gz
  python3 tools/check_release.py --tar dist/ocean-eos-1.0.0.tar.gz --build
  python3 tools/check_release.py --dir /tmp/ocean-eos-1.0.0
  python3 tools/check_release.py --selftest        # 用故意改坏的包验门禁确实会红
退出码：0 通过 / 1 有失败 / 2 前提缺失
"""

from __future__ import annotations

import argparse
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from eoslib import manifest as mf                                 # noqa: E402

REQUIRED = ("LICENSE", "NOTICE", "THIRD_PARTY.md", "README.md", "CHANGELOG.md",
            "VERSION", "docs/README.md", "MANIFEST", "ocean-eos/CMakeLists.txt",
            "ocean-eos/tools/eos", "ocean-eos/tools/resolve_components.py")
FORBIDDEN_PREFIX = ("docs/research/", "docs/proposals/", "docs/releases/",
                    "docs/output/reports/", "docs/architecture/", "ocean-eos/build/")
FORBIDDEN_PARTS = (".git", "__pycache__")

CODE_EXT = (".c", ".h", ".py", ".sh", ".cmake", ".mk", ".yaml", ".yml", ".json", ".txt")
TEXT_EXT = (".md",) + CODE_EXT

# 拆串拼装：避免本脚本自身源码被自己扫中（同 check_license.py 的做法）
LEFTOVER_TOKENS = ("TO" + "DO", "FIX" + "ME", "HA" + "CK")
ABS_PATTERNS = (
    re.compile(r"/home/[A-Za-z0-9_.-]+/"),
    re.compile(r"/Users/[A-Za-z0-9_.-]+/"),
    re.compile(r"/mnt/[A-Za-z0-9_.-]+/"),
    re.compile(r"(?<![A-Za-z0-9_])[A-Za-z]:\\(?:[A-Za-z0-9_. -]+\\){1,}"),
    re.compile(r"(?<![A-Za-z0-9_])[A-Za-z]:/[A-Za-z0-9_.-]+/"),
)
SECRET_PATTERNS = (
    re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----"),
    re.compile(r"AKIA[0-9A-Z]{16}"),
    re.compile(r"(?i)\b(password|passwd|secret|api_key|access_token)\s*[=:]\s*\"[^\"]{4,}\""),
    re.compile(r"(?i)\b(password|passwd|secret|api_key|access_token)\s*[=:]\s*'[^']{4,}'"),
)
# 白名单：driver/_skeleton 是带待办标记的 LL 模板；third_party 是原样随包的第三方源码（不改写）
LEFTOVER_ALLOW = ("ocean-eos/driver/controller/_skeleton/", "ocean-eos/third_party/")
SRC_ONLY_DIRS = ("proposals/", "releases/", "research/", "reports/", "architecture/")
LINK_RE = re.compile(r"!?\[[^\]]*\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")


def strip_code(text: str) -> str:
    out, fence = [], False
    for line in text.splitlines(keepends=True):
        if line.lstrip().startswith("```"):
            fence = not fence
            out.append("\n")
            continue
        out.append("\n" if fence else line)
    return "".join(out)


def extract(tar_path: pathlib.Path, dest: pathlib.Path) -> tuple[pathlib.Path | None, list]:
    errs = []
    try:
        with tarfile.open(tar_path, "r:gz") as tf:
            members = tf.getmembers()
            for m in members:
                if m.name.startswith("/") or ".." in pathlib.PurePosixPath(m.name).parts:
                    errs.append(f"包内路径非法：{m.name}")
                    return None, errs
                if not (m.isfile() or m.isdir()):
                    errs.append(f"包内含非普通文件/目录：{m.name}（符号链接/设备不允许）")
                    return None, errs
            try:
                tf.extractall(dest, filter="data")      # 3.12+：拒绝链接/设备文件；旧版本走上面的成员检查
            except TypeError:
                tf.extractall(dest)
    except (tarfile.TarError, OSError, EOFError) as e:
        return None, [f"解包失败：{e}"]
    tops = [p for p in dest.iterdir() if p.is_dir()]
    if len(tops) != 1:
        return None, [f"顶层应只有一个目录，实为 {[p.name for p in dest.iterdir()]}"[:160]]
    return tops[0], errs


def inspect_pkg(pkg: pathlib.Path) -> tuple[list, dict]:
    errs: list[str] = []
    stats = {"files": 0}

    # A 清单
    merrs, info = mf.verify_dir(pkg, check_extras=True)
    errs += [f"[A] {e}" for e in merrs]
    stats["files"] = info.get("files", 0)
    stats["version"] = info.get("version")

    files = [p for p in pkg.rglob("*") if p.is_file()]
    rels = [p.relative_to(pkg).as_posix() for p in files]
    relset = set(rels)

    # B 必需文件
    for req in REQUIRED:
        if req not in relset:
            errs.append(f"[B] 缺必需文件：{req}")

    # C 无内部杂物
    for rel in rels:
        if rel.startswith(FORBIDDEN_PREFIX):
            errs.append(f"[C] 出现内部目录文件：{rel}")
        parts = rel.split("/")
        if any(x in FORBIDDEN_PARTS for x in parts):
            errs.append(f"[C] 出现版本控制/缓存目录：{rel}")

    # D 内容扫描（文档只查密钥类，代码查 待办标记/绝对路径/密钥）
    n_scan = 0
    for p, rel in zip(files, rels):
        if not rel.lower().endswith(TEXT_EXT):
            continue
        try:
            text = p.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        n_scan += 1
        is_code = not rel.endswith(".md") and not rel.endswith(".txt")
        for pat in SECRET_PATTERNS:
            if pat.search(text):
                errs.append(f"[D] 疑似密钥/口令字面量：{rel}（{pat.pattern[:36]}…）")
        if not is_code or rel.endswith(".json"):
            continue
        if not any(rel.startswith(a) for a in LEFTOVER_ALLOW):
            for i, line in enumerate(text.splitlines(), 1):
                for tok in LEFTOVER_TOKENS:
                    if tok in line:
                        errs.append(f"[D] 代码残留 {tok}：{rel}:{i}")
        for i, line in enumerate(text.splitlines(), 1):
            if line.strip().startswith(("#", "//", "*", "/*", "<!--")):
                continue
            for pat in ABS_PATTERNS:
                m = pat.search(line)
                if m:
                    errs.append(f"[D] 硬编码绝对路径：{rel}:{i}（{m.group(0)[:40]}）")
    stats["scanned"] = n_scan

    # F 文档链接
    for p, rel in zip(files, rels):
        if not rel.endswith(".md") or rel == "MANIFEST":
            continue
        body = strip_code(p.read_text(encoding="utf-8", errors="ignore"))
        body = re.sub(r"`[^`\n]*`", " ", body)
        for m in LINK_RE.finditer(body):
            tgt = m.group(1).split("#", 1)[0].strip()
            if not tgt or "://" in tgt or tgt.startswith(("mailto:", "#")):
                continue
            if any(tgt.startswith(sd) for sd in SRC_ONLY_DIRS):
                continue
            resolved = (p.parent / tgt).resolve()
            try:
                resolved.relative_to(pkg.resolve())
            except ValueError:
                errs.append(f"[F] 文档链接指向包外：{rel} → {tgt}")
                continue
            if resolved.is_dir():
                continue
            if not resolved.exists():
                low = tgt.replace("../", "")
                if any(sd in low for sd in SRC_ONLY_DIRS):
                    continue
                errs.append(f"[F] 文档死链：{rel} → {tgt}")
    return errs, stats


def check_license(pkg: pathlib.Path) -> list:
    tool = ROOT / "tools" / "check_license.py"
    if not tool.is_file():
        return []
    r = subprocess.run([sys.executable, str(tool), "--package", str(pkg), "--quiet"],
                       capture_output=True)
    if r.returncode == 0:
        return []
    return ["[E] check_license --package 未通过：" +
            (r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")).strip()[:300]]


def check_freeze(pkg: pathlib.Path) -> list:
    """[E2] 包内冻结基线门禁（V9-30）：用包自带的 check_api_freeze.py 对包内公共头复核。"""
    tool = pkg / "ocean-eos" / "tools" / "check_api_freeze.py"
    if not tool.is_file():
        return ["[E2] 包内缺 tools/check_api_freeze.py"]
    r = subprocess.run([sys.executable, str(tool), "--quiet"],
                       capture_output=True, cwd=str(pkg / "ocean-eos"))
    if r.returncode == 0:
        return []
    return ["[E2] 接口冻结基线未通过：" +
            (r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")).strip()[:300]]


def build_in_pkg(pkg: pathlib.Path) -> tuple[bool, str]:
    src = pkg / "ocean-eos"
    if not (src / "CMakeLists.txt").is_file():
        return False, "缺 ocean-eos/CMakeLists.txt"
    steps = [
        ["cmake", "-S", str(src), "-B", str(src / "build" / "native"), "-G", "Ninja",
         "-DCMAKE_BUILD_TYPE=Debug",
         "-DEOS_COMPONENTS_FILE=config/components.yaml", "-DEOS_SUBSYSTEMS=all",
         "-DEOS_APP_DEMO=ON", "-DEOS_FRAMEWORK=ON"],
        ["cmake", "--build", str(src / "build" / "native"), "-j", "4"],
        ["ctest", "--test-dir", str(src / "build" / "native"), "--output-on-failure", "-E", "exam_"],
    ]
    for cmd in steps:
        r = subprocess.run(cmd, capture_output=True)
        if r.returncode != 0:
            tail = (r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace"))
            return False, f"{' '.join(cmd[:3])}… 失败（rc={r.returncode}）：{tail[-400:]}"
    return True, "native 构建 + ctest -E exam_ 通过（包内独立目录）"


def selftest() -> int:
    """用很小的假包：正例过、改坏一项即红。"""
    import json
    fails = 0
    with tempfile.TemporaryDirectory(prefix="eos_rel_selftest_") as td:
        pkg = pathlib.Path(td) / "ocean-eos-0.0.1"
        (pkg / "ocean-eos" / "tools").mkdir(parents=True)
        (pkg / "docs").mkdir()
        (pkg / "VERSION").write_text("0.0.1\n", encoding="utf-8")
        for name, body in (("LICENSE", "Apache License\nVersion 2.0\n"),
                           ("NOTICE", "OCEAN_eOS\n"),
                           ("THIRD_PARTY.md", "third party\n"),
                           ("README.md", "# demo\n\n[docs](docs/README.md)\n"),
                           ("CHANGELOG.md", "# changelog\n")):
            (pkg / name).write_text(body, encoding="utf-8")
        (pkg / "docs" / "README.md").write_text("# docs\n\n[手册](output/user/x.md)\n", encoding="utf-8")
        (pkg / "docs" / "output" / "user").mkdir(parents=True)
        (pkg / "docs" / "output" / "user" / "x.md").write_text("# 手册\n", encoding="utf-8")
        (pkg / "ocean-eos" / "CMakeLists.txt").write_text("project(x)\n", encoding="utf-8")
        (pkg / "ocean-eos" / "tools" / "eos").write_text("#!/usr/bin/env python3\n",
                                                         encoding="utf-8")
        (pkg / "ocean-eos" / "tools" / "resolve_components.py").write_text("# x\n",
                                                                           encoding="utf-8")
        arts = [mf.artifact(p.relative_to(pkg).as_posix(), p.read_bytes())
                for p in sorted(pkg.rglob("*")) if p.is_file()]
        man = mf.make_manifest("release", "0.0.1", arts)
        (pkg / "MANIFEST").write_text(mf.dumps(man), encoding="utf-8")

        e0, _ = inspect_pkg(pkg)
        print(f"  {'PASS' if not e0 else 'FAIL'} 正例小包无问题" + (f" → {e0[:2]}" if e0 else ""))
        fails += 1 if e0 else 0

        # 反例 1：内容篡改（清单 sha 不符）
        (pkg / "ocean-eos" / "CMakeLists.txt").write_text("project(x)\n# tampered\n",
                                                           encoding="utf-8")
        e1, _ = inspect_pkg(pkg)
        ok = any(("sha256 不符" in x) or ("大小不符" in x) for x in e1)
        print(f"  {'PASS' if ok else 'FAIL'} 篡改被拦（大小/sha256 不符）")
        fails += 0 if ok else 1
        (pkg / "ocean-eos" / "CMakeLists.txt").write_text("project(x)\n", encoding="utf-8")

        # 反例 2：内部文档混入（未登记也同时被 A 拦）
        (pkg / "docs" / "proposals").mkdir()
        (pkg / "docs" / "proposals" / "x.md").write_text("# 内部\n", encoding="utf-8")
        e2, _ = inspect_pkg(pkg)
        ok = any("[C] 出现内部目录文件" in x for x in e2)
        print(f"  {'PASS' if ok else 'FAIL'} 内部文档混入被拦")
        fails += 0 if ok else 1
        shutil.rmtree(pkg / "docs" / "proposals")

        # 反例 3：代码待办标记残留
        (pkg / "ocean-eos" / "tools" / "x.sh").write_text("# TO" + "DO: later\n", encoding="utf-8")
        arts = [mf.artifact(p.relative_to(pkg).as_posix(), p.read_bytes())
                for p in sorted(pkg.rglob("*")) if p.is_file() and p.name != "MANIFEST"]
        man = mf.make_manifest("release", "0.0.1", arts)
        (pkg / "MANIFEST").write_text(mf.dumps(man), encoding="utf-8")
        e3, _ = inspect_pkg(pkg)
        ok = any("代码残留" in x for x in e3)
        print(f"  {'PASS' if ok else 'FAIL'} 待办标记残留被拦")
        fails += 0 if ok else 1

        # 反例 4：缺 LICENSE
        (pkg / "LICENSE").unlink()
        arts = [mf.artifact(p.relative_to(pkg).as_posix(), p.read_bytes())
                for p in sorted(pkg.rglob("*")) if p.is_file() and p.name != "MANIFEST"]
        (pkg / "MANIFEST").write_text(mf.dumps(mf.make_manifest("release", "0.0.1", arts)),
                                      encoding="utf-8")
        e4, _ = inspect_pkg(pkg)
        ok = any("缺必需文件：LICENSE" in x for x in e4)
        print(f"  {'PASS' if ok else 'FAIL'} 缺 LICENSE 被拦")
        fails += 0 if ok else 1
        _ = json
    print(f"[check_release] selftest {'PASS' if fails == 0 else 'FAIL'}")
    return 0 if fails == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tar", help="发布包 tar.gz 路径")
    ap.add_argument("--dir", help="已解包目录（顶层 ocean-eos-<ver>/）")
    ap.add_argument("--expect", help="期望版本（可选；默认等于 VERSION 文件）")
    ap.add_argument("--build", action="store_true", help="解包后独立跑 native 构建 + ctest")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    if args.selftest:
        return selftest()
    if not args.tar and not args.dir:
        ap.print_help()
        return 2

    tmp = None
    try:
        if args.tar:
            tp = pathlib.Path(args.tar)
            if not tp.is_file():
                print(f"[release] ✘ 找不到发布包：{tp}", file=sys.stderr)
                return 2
            sha_file = tp.with_name(tp.name + ".sha256")
            if sha_file.is_file():
                want = sha_file.read_text(encoding="utf-8").split()[0].strip()
                got = mf.sha256_file(tp)
                if want != got:
                    print(f"[release] ✘ {tp.name} 的 sha256 与 {sha_file.name} 不符", file=sys.stderr)
                    return 1
            tmp = pathlib.Path(tempfile.mkdtemp(prefix="eos_release_check_"))
            pkg, xerrs = extract(tp, tmp)
            if pkg is None:
                for e in xerrs:
                    print(f"[release] ✘ {e}")
                return 1
        else:
            pkg = pathlib.Path(args.dir).resolve()
            if not pkg.is_dir():
                print(f"[release] ✘ 不是目录：{pkg}", file=sys.stderr)
                return 2

        errs, stats = inspect_pkg(pkg)
        errs += check_license(pkg)
        errs += check_freeze(pkg)

        if args.expect:
            if stats.get("version") != args.expect:
                errs.append(f"包版本 {stats.get('version')} ≠ --expect {args.expect}")
        vfile = pkg / "VERSION"
        if vfile.is_file() and pkg.name.startswith("ocean-eos-"):
            want_dir = "ocean-eos-" + vfile.read_text(encoding="utf-8").strip()
            if pkg.name != want_dir:
                errs.append(f"解包目录名 {pkg.name} ≠ {want_dir}")

        build_msg = None
        if args.build and not errs:
            ok, build_msg = build_in_pkg(pkg)
            if not ok:
                errs.append(f"[G] {build_msg}")

        if errs:
            for e in errs[:40]:
                print(f"[release] ✘ {e}")
            if len(errs) > 40:
                print(f"[release] … 另有 {len(errs) - 40} 项")
            print(f"[release] 失败 {len(errs)} 项（包内容不合发布要求）")
            return 1
        if not args.quiet:
            print(f"[release] ✔ 发布包通过：版本 {stats.get('version')} · "
                  f"{stats.get('files')} 个文件 · 扫描 {stats.get('scanned')} 个文本文件 · "
                  f"无内部文档/无待办标记/无硬编码路径/无密钥/许可齐全/链接有效")
            if build_msg:
                print(f"[release] ✔ {build_msg}")
        return 0
    finally:
        if tmp is not None:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
