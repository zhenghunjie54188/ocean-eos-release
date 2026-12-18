# -*- coding: utf-8 -*-
"""
version.py —— 版本单源（V0.9 / V9-18）

单源：仓库根 `VERSION`（语义化三段 `MAJOR.MINOR.PATCH`，当前 `1.0.0`）。
  - 构建：CMake 从 `../VERSION` 读出并注入 `EOS_VERSION_STR`（eos_flags / esp32 eos 组件）
  - 启动：`app_main` 打 `[boot] 固件 Ocean_eOS V<ver>（API 1）`；`eos_version_string()` 返回 `<ver>`
  - 工具：`tools/eos --version` 从本模块取
  - 发布：`tools/release.sh` 用同一值命名发布包与 MANIFEST；`check_release.py` 校验一致

标签规则（立项 §5.1）：`v<ver>` 只打在 `release/v<major>.<minor>` 分支上，且**只在项目负责人
明确指示发布时创建** —— 本模块与发布脚本都不打标签。
"""

from __future__ import annotations

import pathlib
import re

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent   # ocean-eos/
REPO = ROOT.parent                                               # 仓库根（VERSION 在此）
FALLBACK = "0.0.0-dev"

_SEMVER = re.compile(r"^(\d+)\.(\d+)\.(\d+)$")


def version_path() -> pathlib.Path:
    return REPO / "VERSION"


def read_version() -> str:
    """读仓库根 VERSION（去空白）。文件不存在时返回兜底串（不冒充正式版本）。"""
    p = version_path()
    if not p.is_file():
        return FALLBACK
    return p.read_text(encoding="utf-8").strip() or FALLBACK


def parse(ver: str | None = None) -> tuple[int, int, int] | None:
    """'0.9.0' → (0, 9, 0)；非两段/三段语义化数字返回 None。"""
    v = read_version() if ver is None else ver.strip()
    m = _SEMVER.match(v)
    if not m:
        return None
    return int(m.group(1)), int(m.group(2)), int(m.group(3))


def is_valid(ver: str | None = None) -> bool:
    return parse(ver) is not None


def tag(ver: str | None = None) -> str:
    return "v" + (read_version() if ver is None else ver.strip())


def release_branch(ver: str | None = None) -> str:
    """发布分支名 `release/vMAJOR.MINOR`（从 main 切出，只收修复与回滚）。"""
    p = parse(ver)
    if p is None:
        return "release/v?"
    return f"release/v{p[0]}.{p[1]}"
