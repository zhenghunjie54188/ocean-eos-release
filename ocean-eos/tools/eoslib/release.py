# -*- coding: utf-8 -*-
"""
release.py —— 发布包装配（V0.9 / V9-19；`tools/release.sh` 的实现）

产出（默认 `dist/`）：
  `ocean-eos-<ver>.tar.gz`          白名单入包的整洁发布包（顶层目录 `ocean-eos-<ver>/`）
  `ocean-eos-<ver>.tar.gz.sha256`   sha256sum -c 可直接校验
  包内根 `MANIFEST`                  `eoslib.manifest` 的 `eos.manifest/1` 清单（全文件 sha256）

入包白名单（V1.0 发布口径 = 芯片无关示例版）：
  根：VERSION / LICENSE / NOTICE / THIRD_PARTY.md / README.md / CHANGELOG.md
  ocean-eos/**（框架全量：kernel / driver / foundation / framework / components / config / cmake /
    tools / board / tests + 一个示例驱动 driver/peripheral/led.c + 一个示例 demo apps/demo +
    PC 模拟平台 driver/controller/host + board/targets/host.yaml；排除 build/、__pycache__、sdkconfig*）
  排除（仅源码仓提供）：driver/controller/{esp32s3,stm32f4}/*.c（保留各 bundle.json 部件声明）、esp32/、apps/min/、
    driver/peripheral/sensor/（sht30）、非 host 的 board/targets/*.yaml、*_esp32.sh / zephyr 脚本、
    tests/hdf/test_i2c_sht30.c、docs/output/developer/07-ESP32-S3移植指南.md
  docs/output/{developer,standards,user,delivery}/**（排除 .gitkeep）
  docs/README.md（发布包版导航，由本脚本生成——不打包仓内的 docs/README.md，它指向内部目录）

不入包（内部过程文档，仅源码仓提供）：docs/research、docs/proposals、docs/releases、
docs/output/reports、docs/output/00-输出文档说明.md、docs/architecture、.git、build/、dist/。

发布纪律（立项 §5.1）：本脚本**不打标签、不推送、不分发**。`v<ver>` 标签与 `release/vX.Y`
分支只在项目负责人明确指示发布时由人工创建；本脚本可在本地自测出包。

确定性：文件按路径排序、tar mtime 取提交时间（或 SOURCE_DATE_EPOCH）、gzip mtime=0、
uid/gid=0、权限只区分 0644/0755 —— 同一提交重复打包字节一致。
"""

from __future__ import annotations

import os
import pathlib
import subprocess
import sys
import tarfile
import gzip
import io

if __package__ in (None, ""):                                   # 允许 `python tools/eoslib/release.py`
    sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
    from eoslib import manifest as mf                           # noqa: E402
    from eoslib import version as verlib                        # noqa: E402
else:
    from . import manifest as mf                                # noqa: E402
    from . import version as verlib                             # noqa: E402

ROOT = verlib.ROOT
REPO = verlib.REPO

TOP_FILES = {"VERSION", "LICENSE", "NOTICE", "THIRD_PARTY.md", "CHANGELOG.md", "README.md"}
DOC_DIRS = ("docs/output/developer/", "docs/output/standards/",
            "docs/output/user/", "docs/output/delivery/")
PKG_README = """# OCEAN_eOS {ver} 文档导航（发布包）

本目录是发布包随附的**对外文档**（规范 / 开发者指南 / 用户手册 / 方案书）。
完整文档体系（架构设计、立项与交付报告、过程报告）在源码仓库 `docs/` 中，不随发布包分发。

| 读者 | 从这里开始 |
|---|---|
| 使用者（拿板子/固件的人） | [output/user/01-用户手册.md](output/user/01-用户手册.md) |
| 二次开发者（裁剪 / 驱动 / 业务） | [output/developer/01-接口文档说明.md](output/developer/01-接口文档说明.md) · **[08-API参考.md](output/developer/08-API参考.md)** · [02-移植指南.md](output/developer/02-移植指南.md) · [05-裁剪手册.md](output/developer/05-裁剪手册.md) |
| 组件开发者 | [output/developer/03-组件开发指南.md](output/developer/03-组件开发指南.md) · [08-API参考.md](output/developer/08-API参考.md) |
| 调试 / 测试 | [output/developer/04-调试与测试指南.md](output/developer/04-调试与测试指南.md) · [06-性能基线.md](output/developer/06-性能基线.md) |
| 质量 / 评审 / 合规 | [output/standards/01-编码规范.md](output/standards/01-编码规范.md) · [05-Git提交规范.md](output/standards/05-Git提交规范.md) · [06-第三方许可证.md](output/standards/06-第三方许可证.md) · [07-接口冻结清单.md](output/standards/07-接口冻结清单.md) |
| 决策 / 方案 | [output/delivery/proposal/eos-方案书-v1.0.md](output/delivery/proposal/eos-方案书-v1.0.md) |

本包是**芯片无关的示例发布版**：框架全量（kernel / driver / foundation / framework / components 全子系统）+
一个示例驱动（`driver/peripheral/led.c`）+ 一个示例 demo（`apps/demo/`）+ PC 模拟平台（`driver/controller/host/`、
`board/targets/host.yaml`）。各芯片移植层、芯片板表与 ESP-IDF 工程在源码仓库中提供，不在本包内。

验收入口（在包根执行）：`./ocean-eos/tools/eos accept --check` → `./ocean-eos/tools/eos build`。
"""


def _git(args: list[str]) -> tuple[int, bytes]:
    try:
        r = subprocess.run(["git", "-C", str(REPO)] + args, capture_output=True)
    except OSError:
        return 2, b""
    return r.returncode, r.stdout


def collect_sources() -> tuple[list[tuple[str, str]], str | None]:
    """返回 [(rel_path, mode)]，rel 相对仓库根。优先 git 索引（含已暂存新文件），否则走目录。"""
    out: list[tuple[str, str]] = []
    rc, raw = _git(["ls-files", "-s", "-z"])
    if rc == 0 and raw:
        for rec in raw.split(b"\0"):
            if not rec:
                continue
            meta, _, path = rec.partition(b"\t")
            mode = meta.split(b" ")[0].decode()
            rel = path.decode("utf-8", errors="replace")
            out.append((rel, "755" if mode == "100755" else "644"))
        return out, None
    # 非 git 目录（例如从包解出的源码再打包）：按目录遍历
    for p in sorted(REPO.rglob("*")):
        if not p.is_file():
            continue
        rel = p.relative_to(REPO).as_posix()
        if rel.startswith(("dist/", ".git/")) or "/build/" in rel or rel.endswith(".pyc"):
            continue
        mode = "755" if os.access(p, os.X_OK) and not rel.endswith((".c", ".h", ".md", ".json")) else "644"
        out.append((rel, mode))
    return out, None


# V1.0 发布口径（发布包 = 芯片无关示例版）：只带一个示例驱动（led）+ 一个示例 demo（apps/demo），
# 不针对任何芯片 —— 各芯片控制器 LL / 板表 / ESP-IDF 工程 / 芯片移植指南只在源码仓提供。
# 框架本体（kernel / driver / foundation / framework / components 全子系统）全量交付，不裁任何子系统。
PKG_EXCLUDE_PREFIXES = (
    "ocean-eos/board/mcu/stm32f4/",                  # 芯片启动文件 / 链接脚本 / 串口链接
    "ocean-eos/board/mcu/esp32s3/",
    "ocean-eos/esp32/",                              # ESP-IDF 工程
    "ocean-eos/apps/min/",                           # 第二个 app（只留 apps/demo）
    "ocean-eos/driver/peripheral/sensor/",           # 第二个器件驱动示例 sht30（只留 led.c）
    "docs/output/developer/07-ESP32-S3移植指南.md",
)
PKG_EXCLUDE_FILES = {
    # 芯片控制器 LL 实现不随包（只留 bundle.json 部件声明：resolve_components 的 PART_BUNDLES 必查）
    "ocean-eos/driver/controller/stm32f4/stm32f4_gpio_ll.c",
    "ocean-eos/driver/controller/stm32f4/stm32f4_i2c_ll.c",
    "ocean-eos/driver/controller/stm32f4/stm32f4_pwm_ll.c",
    "ocean-eos/driver/controller/esp32s3/esp32s3_gpio_ll.c",
    "ocean-eos/driver/controller/esp32s3/esp32s3_i2c_ll.c",
    "ocean-eos/driver/controller/esp32s3/esp32s3_pwm_ll.c",
    "ocean-eos/board/targets/esp32s3-yd23.yaml",
    "ocean-eos/board/targets/stm32f4ve-devebox.yaml",
    "ocean-eos/board/targets/stm32f4ve-devebox-renode.yaml",
    "ocean-eos/tools/build_esp32.sh",
    "ocean-eos/tools/flash_esp32.sh",
    "ocean-eos/tools/setup_esp32.sh",
    "ocean-eos/tools/zephyr_build.sh",
    "ocean-eos/tools/setup_zephyr.sh",
    "ocean-eos/tests/hdf/test_i2c_sht30.c",          # 依赖 sht30 示例驱动的测试（CMake 有 EXISTS 守卫）
}


def wanted(rel: str) -> bool:
    if rel in TOP_FILES:
        return True
    if rel.startswith("ocean-eos/"):
        if rel.startswith(("ocean-eos/build/", "ocean-eos/dist/", "ocean-eos/esp32/build/")) \
           or "/__pycache__/" in rel or rel.endswith((".pyc", ".pyo", ".orig", ".rej")):
            return False
        if rel.startswith("ocean-eos/esp32/sdkconfig"):
            return False
        if rel in PKG_EXCLUDE_FILES or rel.startswith(PKG_EXCLUDE_PREFIXES):
            return False
        return True
    if rel.startswith(DOC_DIRS):
        if rel in PKG_EXCLUDE_FILES or rel.startswith(PKG_EXCLUDE_PREFIXES):
            return False
        return not rel.endswith(".gitkeep") and not rel.endswith("/")
    return False


def collect_package(ver: str) -> list[dict]:
    """返回 [{rel, mode, data}]，含生成文件；按 rel 排序。"""
    srcs, _ = collect_sources()
    items: list[dict] = []
    for rel, mode in srcs:
        if not wanted(rel):
            continue
        p = REPO / rel
        if not p.is_file():
            continue
        items.append({"rel": rel, "mode": mode, "data": p.read_bytes()})
    gen = PKG_README.format(ver=ver).encode("utf-8")
    items.append({"rel": "docs/README.md", "mode": "644", "data": gen})
    seen = set()
    uniq = []
    for it in sorted(items, key=lambda x: x["rel"]):
        if it["rel"] in seen:
            continue
        seen.add(it["rel"])
        uniq.append(it)
    return uniq


def _epoch() -> int:
    env = os.environ.get("SOURCE_DATE_EPOCH")
    if env and env.isdigit():
        return int(env)
    rc, out = _git(["log", "-1", "--format=%ct"])
    if rc == 0 and out.strip().isdigit():
        return int(out.strip())
    return 0


def build(ver: str, outdir: pathlib.Path, min_from: str = "0.8.0") -> dict:
    items = collect_package(ver)
    artifacts = [mf.artifact(it["rel"], it["data"]) for it in items]
    rc, out = _git(["rev-parse", "HEAD"])
    commit = out.decode().strip() if rc == 0 else None
    man = mf.make_manifest("release", ver, artifacts, min_from_version=min_from, commit=commit)
    man_bytes = mf.dumps(man).encode("utf-8")

    prefix = f"ocean-eos-{ver}"
    epoch = _epoch()
    outdir.mkdir(parents=True, exist_ok=True)
    tar_path = outdir / f"{prefix}.tar.gz"

    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, mtime=0, compresslevel=9) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as tf:
            all_entries = items + [{"rel": mf.MANIFEST_NAME, "mode": "644", "data": man_bytes}]
            for it in sorted(all_entries, key=lambda x: x["rel"]):
                ti = tarfile.TarInfo(name=f"{prefix}/{it['rel']}")
                ti.size = len(it["data"])
                ti.mtime = epoch
                ti.mode = 0o755 if it["mode"] == "755" else 0o644
                ti.uid = ti.gid = 0
                ti.uname = ti.gname = ""
                tf.addfile(ti, io.BytesIO(it["data"]))
    blob = buf.getvalue()
    tar_path.write_bytes(blob)
    digest = mf.sha256_bytes(blob)
    sha_path = outdir / f"{prefix}.tar.gz.sha256"
    sha_path.write_text(f"{digest}  {tar_path.name}\n", encoding="utf-8")

    return {"version": ver, "tag": verlib.tag(ver), "commit": commit,
            "tar": str(tar_path), "sha256": digest, "sha_file": str(sha_path),
            "files": len(items) + 1, "bytes": len(blob), "outdir": str(outdir)}


def main(argv: list[str] | None = None) -> int:
    import argparse
    ap = argparse.ArgumentParser(prog="release.py", description="装配整洁发布包（不打标签、不发布）")
    ap.add_argument("version", nargs="?", help="版本号（默认读仓库根 VERSION）")
    ap.add_argument("--out", default=str(REPO / "dist"), help="输出目录（默认 dist/）")
    ap.add_argument("--min-from", default="0.8.0", help="可升级的最低旧版本（MANIFEST.min_from_version）")
    ap.add_argument("--list", action="store_true", help="只列出入包文件，不打包")
    args = ap.parse_args(argv)

    cur = verlib.read_version()
    ver = args.version or cur
    if not verlib.is_valid(ver):
        print(f"[release] ✘ 版本号非法：{ver!r}（要 MAJOR.MINOR.PATCH，单源是仓库根 VERSION）",
              file=sys.stderr)
        return 2
    if ver != cur:
        print(f"[release] ✘ {ver} 与仓库根 VERSION ({cur}) 不一致 —— 版本单源，先改 VERSION"
              f"（立项 §5.1 / V9-18）", file=sys.stderr)
        return 2

    if args.list:
        for it in collect_package(ver):
            print(it["rel"])
        return 0

    info = build(ver, pathlib.Path(args.out), args.min_from)
    print(f"[release] 版本 {info['version']}（tag 应为 {info['tag']}，分支 {verlib.release_branch(ver)}）"
          f" · commit {(info['commit'] or '未知')[:10]} · {info['files']} 个文件")
    print(f"[release] 产出：{info['tar']}（{info['bytes'] / 1024:.1f} KB）")
    print(f"[release] sha256：{info['sha256']}")
    print(f"[release] 校验：python3 tools/check_release.py --tar {info['tar']}")
    print("[release] 说明：未创建 git tag、未推送、未对外分发"
          "（发布纪律：仅在项目负责人明确指示发布时人工打标签）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
