# -*- coding: utf-8 -*-
"""
manifest.py —— 发布/更新清单（MANIFEST）的生成与校验（V0.9 / V9-19 / V9-31）

格式（schema = `eos.manifest/1`，发布清单与 OTA 更新清单共用同一结构）：

```json
{
  "schema": "eos.manifest/1",
  "kind": "release",                // release（发布包）| ota（升级包）
  "version": "1.0.0",
  "hw": ["host", "stm32f4", "esp32s3"],
  "api_abi": {"api_version": 1, "framework_api_version": 1,
              "hdi": {"major": 1, "minor": 0, "patch": 0}},
  "min_from_version": "0.8.0",      // 可升级的最低旧版本（防降级见 0.8 状态机）
  "commit": "…",                     // 可追溯的 git 提交（未入库时为 null）
  "built_at": "2026-12-18T00:00:00Z",
  "artifacts": [{"name": "…", "size": 123, "sha256": "…"}],
  "signature": {"alg": "none", "value": null}
}
```

本模块只做数据结构与「磁盘 ↔ 清单」一致性；发布包装配在 `eoslib.release`，
校验入口是 `tools/check_release.py` 与 `tools/eos accept --check`。
签名（HMAC-SHA256）在 0.8 批接入 `eoslib.ota_manifest`，本模块保留字段占位。
"""

from __future__ import annotations

import datetime
import hashlib
import json
import pathlib

SCHEMA = "eos.manifest/1"
MANIFEST_NAME = "MANIFEST"

# 校验时允许出现在包内但不在清单里的条目（构建/工具运行期产物）
IGNORE_PARTS = {"build", ".git", "__pycache__", "dist", ".pytest_cache"}
IGNORE_SUFFIX = (".pyc", ".pyo")


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(p: pathlib.Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def artifact(name: str, data: bytes) -> dict:
    return {"name": name, "size": len(data), "sha256": sha256_bytes(data)}


def now_iso() -> str:
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def make_manifest(kind: str, version: str, artifacts: list, *,
                  hw: list | None = None,
                  api_abi: dict | None = None,
                  min_from_version: str = "0.8.0",
                  commit: str | None = None,
                  built_at: str | None = None,
                  signature: dict | None = None) -> dict:
    return {
        "schema": SCHEMA,
        "kind": kind,
        "version": version,
        "hw": list(hw or ["host", "stm32f4", "esp32s3"]),
        "api_abi": api_abi or {"api_version": 1, "framework_api_version": 1,
                               "hdi": {"major": 1, "minor": 0, "patch": 0}},
        "min_from_version": min_from_version,
        "commit": commit,
        "built_at": built_at or now_iso(),
        "artifacts": sorted(artifacts, key=lambda a: a["name"]),
        "signature": signature or {"alg": "none", "value": None},
    }


def dumps(manifest: dict) -> str:
    return json.dumps(manifest, ensure_ascii=False, indent=1, sort_keys=True) + "\n"


def load(path: pathlib.Path) -> tuple[dict | None, str | None]:
    if not path.is_file():
        return None, f"找不到清单：{path}"
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except Exception as e:  # noqa: BLE001
        return None, f"清单不是合法 JSON：{path}（{e}）"
    if not isinstance(data, dict):
        return None, f"清单顶层应为对象：{path}"
    if data.get("schema") != SCHEMA:
        return None, f"清单 schema 不符：{data.get('schema')!r}（期望 {SCHEMA}）"
    if not isinstance(data.get("artifacts"), list):
        return None, "清单缺 artifacts 列表"
    return data, None


def _ignored(rel: str) -> bool:
    parts = set(rel.split("/"))
    if parts & IGNORE_PARTS:
        return True
    return rel.endswith(IGNORE_SUFFIX)


def verify_dir(root: pathlib.Path, *, check_extras: bool = True) -> tuple[list, dict]:
    """核对目录与清单一致。返回 (errs, info)。

    检查：清单可解析 / 版本与 VERSION 一致 / 每个 artifact 存在且大小与 sha256 一致 /
    无未登记文件（忽略 build/、__pycache__ 等运行期目录）。
    """
    errs: list[str] = []
    info: dict = {"files": 0, "bytes": 0}
    man, err = load(root / MANIFEST_NAME)
    if err:
        return [err], info
    assert man is not None
    info["version"] = man.get("version")

    vfile = root / "VERSION"
    if vfile.is_file():
        disk_ver = vfile.read_text(encoding="utf-8").strip()
        if disk_ver != man.get("version"):
            errs.append(f"VERSION={disk_ver!r} 与清单 version={man.get('version')!r} 不一致")
    else:
        errs.append("包根缺 VERSION（版本单源）")

    listed = set()
    for a in man["artifacts"]:
        name = a.get("name")
        if not name or not isinstance(name, str) or name.startswith("/") or ".." in name.split("/"):
            errs.append(f"清单条目非法：{a!r}")
            continue
        listed.add(name)
        p = root / name
        if not p.is_file():
            errs.append(f"清单条目缺失：{name}")
            continue
        if p.stat().st_size != a.get("size"):
            errs.append(f"大小不符：{name}（清单 {a.get('size')} / 实际 {p.stat().st_size}）")
            continue
        if sha256_file(p) != a.get("sha256"):
            errs.append(f"sha256 不符：{name}")
            continue
        info["files"] += 1
        info["bytes"] += int(a.get("size") or 0)

    if check_extras:
        for p in sorted(root.rglob("*")):
            if not p.is_file():
                continue
            rel = p.relative_to(root).as_posix()
            if rel == MANIFEST_NAME or rel in listed:
                continue
            if _ignored(rel):
                continue
            errs.append(f"未登记文件（不在 MANIFEST）：{rel}")
    return errs, info
