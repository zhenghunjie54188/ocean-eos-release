# -*- coding: utf-8 -*-
"""
ota.py —— 发布版本更新机制：清单（manifest）/ 签名 / 版本规则 / native 文件后端仿真
（V0.9 / V9-31 … V9-33；立项 §9.1）

清单 schema `eos.ota.manifest/1`：

```json
{
  "schema": "eos.ota.manifest/1",
  "version": "0.10.0",
  "hw": ["esp32s3-yd23", "host"],
  "min_from_version": "1.0.0",
  "artifacts": [{"name": "ocean_eos_esp32.bin", "size": 123, "sha256": "…"}],
  "signature": {"alg": "HMAC-SHA256", "key_id": "…", "value": "…"}
}
```

- **签名规范**：对「去掉 `signature` 键后的规范 JSON」做 HMAC-SHA256。规范 JSON =
  `json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False)` 的 UTF-8 字节。
  `key_id` = sha256(key) 前 8 个 hex（便于识别用哪把钥匙，不泄露钥匙）。
  密钥不入库：由 `--key-hex` 或 `--key-file` 传入；selftest 用固定**测试**钥匙（非秘密）。
- **版本规则**（取代价优先级）：只能升级；同级需显式 `allow_equal`；降级需显式
  `allow_downgrade`（默认拒绝）；`current_version < min_from_version` 拒绝（需先升到中间版本）。
- **防篡改**：镜像大小/sha256 逐条核对；签名不符 / 未签名（除非 `allow_unsigned`）拒绝；
  缺字段 / 未知 schema / 硬件不匹配拒绝。

native 文件后端仿真（`apply_update` / `boot`）：两槽为两个文件 + `meta.json`，
语义对齐 C 组件 `components/update/ota`（A/B 双槽 + 试运行 + 未确认重启即回滚）。
"""

from __future__ import annotations

import hashlib
import hmac
import json
import os
import pathlib
import re

SCHEMA = "eos.ota.manifest/1"
SIG_ALG = "HMAC-SHA256"
_SEMVER = re.compile(r"^(\d+)\.(\d+)\.(\d+)$")
_HEX64 = re.compile(r"^[0-9a-f]{64}$")


class OtaError(Exception):
    """清单/签名/版本规则/状态机违规。"""


# ─────────────────────────── 版本 ───────────────────────────

def parse_version(v: str) -> tuple[int, int, int]:
    m = _SEMVER.match(str(v).strip()) if v is not None else None
    if not m:
        raise OtaError(f"版本号非法：{v!r}（要 MAJOR.MINOR.PATCH）")
    return int(m.group(1)), int(m.group(2)), int(m.group(3))


# ─────────────────────────── 清单 / 签名 ───────────────────────────

def sha256_bytes(b: bytes) -> str:
    return hashlib.sha256(b).hexdigest()


def sha256_file(p: pathlib.Path) -> str:
    h = hashlib.sha256()
    with p.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def canonical_bytes(man: dict) -> bytes:
    body = {k: v for k, v in man.items() if k != "signature"}
    return json.dumps(body, sort_keys=True, separators=(",", ":"),
                      ensure_ascii=False).encode("utf-8")


def key_id(key: bytes) -> str:
    return hashlib.sha256(key).hexdigest()[:8]


def sign_manifest(man: dict, key: bytes) -> dict:
    """就地写入 signature 字段并返回该清单（去掉旧签名后重算）。"""
    man.pop("signature", None)
    mac = hmac.new(key, canonical_bytes(man), hashlib.sha256).hexdigest()
    man["signature"] = {"alg": SIG_ALG, "key_id": key_id(key), "value": mac}
    return man


def signature_ok(man: dict, key: bytes) -> bool:
    sig = man.get("signature")
    if not isinstance(sig, dict) or sig.get("alg") != SIG_ALG:
        return False
    val = sig.get("value")
    if not isinstance(val, str) or not _HEX64.match(val):
        return False
    want = hmac.new(key, canonical_bytes(man), hashlib.sha256).hexdigest()
    return hmac.compare_digest(want, val)


def make_manifest(version: str, hw: list, artifacts: list,
                  min_from_version: str, key: bytes | None = None) -> dict:
    """artifacts: [(name, bytes)] → 清单 dict（key 非空则带签名）。"""
    parse_version(version)
    parse_version(min_from_version)
    if parse_version(min_from_version) > parse_version(version):
        raise OtaError(f"min_from_version {min_from_version} 高于目标版本 {version}")
    arts = []
    for name, data in artifacts:
        if not name or "/" in name or "\\" in name or name in (".", ".."):
            raise OtaError(f"artifact 名非法：{name!r}")
        arts.append({"name": name, "size": len(data), "sha256": sha256_bytes(data)})
    if not arts:
        raise OtaError("至少需要一个镜像 artifact")
    man = {
        "schema": SCHEMA,
        "version": str(version).strip(),
        "hw": sorted(set(hw)),
        "min_from_version": str(min_from_version).strip(),
        "artifacts": sorted(arts, key=lambda a: a["name"]),
        "signature": {"alg": "none", "value": None},
    }
    if key:
        sign_manifest(man, key)
    return man


# ─────────────────────────── 校验 ───────────────────────────

def verify_manifest(man: dict, *, images: dict | None = None, hw: str | None = None,
                    current_version: str | None = None, key: bytes | None = None,
                    allow_unsigned: bool = False, allow_downgrade: bool = False,
                    allow_equal: bool = False) -> list:
    """返回错误列表（空 = 通过）。images: {name: bytes或path}（给了就逐条核对大小/sha256）。"""
    errs: list[str] = []
    if not isinstance(man, dict):
        return ["清单不是 JSON 对象"]

    # 1) 结构与必需字段
    for k in ("schema", "version", "hw", "min_from_version", "artifacts", "signature"):
        if k not in man:
            errs.append(f"缺字段：{k}")
    if man.get("schema") != SCHEMA:
        errs.append(f"schema 不符：{man.get('schema')!r}（要 {SCHEMA}）")
    if errs:
        return errs

    try:
        target = parse_version(man["version"])
    except OtaError as e:
        return [str(e)]
    try:
        min_from = parse_version(man["min_from_version"])
    except OtaError as e:
        return [str(e)]

    hws = man["hw"]
    if not isinstance(hws, list) or not hws or not all(isinstance(x, str) and x for x in hws):
        errs.append("hw 应为非空字符串列表")

    arts = man["artifacts"]
    if not isinstance(arts, list) or not arts:
        errs.append("artifacts 应为非空列表")
    else:
        for i, a in enumerate(arts):
            if not isinstance(a, dict):
                errs.append(f"artifacts[{i}] 非对象")
                continue
            name = a.get("name")
            if not isinstance(name, str) or not name or "/" in name or "\\" in name \
               or name in (".", ".."):
                errs.append(f"artifacts[{i}].name 非法：{name!r}")
            if not isinstance(a.get("size"), int) or a.get("size", -1) < 0:
                errs.append(f"artifacts[{i}].size 非负整数")
            sh = a.get("sha256")
            if not isinstance(sh, str) or not _HEX64.match(sh):
                errs.append(f"artifacts[{i}].sha256 应为 64 位小写 hex")

    # 2) 签名（未签名默认拒绝）
    sig = man.get("signature")
    signed = isinstance(sig, dict) and sig.get("alg") == SIG_ALG and \
        isinstance(sig.get("value"), str) and _HEX64.match(sig.get("value") or "")
    if not signed:
        if not allow_unsigned:
            errs.append("未签名（或签名结构非法）——默认拒绝，需 --allow-unsigned 才放行")
    elif key is None:
        errs.append("清单已签名但未提供校验密钥（--key-hex / --key-file）")
    elif not signature_ok(man, key):
        errs.append("签名不符（清单被篡改或密钥不对）")

    # 3) 硬件匹配
    if hw is not None and isinstance(hws, list) and hw not in hws:
        errs.append(f"硬件不匹配：目标 hw={hw!r}，清单支持 {hws}")

    # 4) 镜像内容
    if images is not None and isinstance(arts, list):
        for a in arts:
            if not isinstance(a, dict) or not isinstance(a.get("name"), str):
                continue
            if a["name"] not in images:
                errs.append(f"缺镜像：{a['name']}")
                continue
            blob = images[a["name"]]
            if isinstance(blob, (str, pathlib.Path)):
                p = pathlib.Path(blob)
                if not p.is_file():
                    errs.append(f"缺镜像文件：{a['name']}")
                    continue
                size = p.stat().st_size
                digest = sha256_file(p)
            else:
                blob = bytes(blob)
                size = len(blob)
                digest = sha256_bytes(blob)
            if a.get("size") != size:
                errs.append(f"镜像大小不符：{a['name']}（清单 {a.get('size')} / 实际 {size}）")
            elif a.get("sha256") != digest:
                errs.append(f"镜像摘要不符：{a['name']}（内容被篡改）")

    # 5) 版本规则
    if current_version is not None:
        try:
            cur = parse_version(current_version)
        except OtaError as e:
            return errs + [str(e)]
        if target < cur and not allow_downgrade:
            errs.append(f"禁止降级：当前 {current_version} → 目标 {man['version']}"
                        f"（确需降级显式给 --allow-downgrade）")
        elif target == cur and not allow_equal:
            errs.append(f"同版本重装：当前 {current_version} → 目标 {man['version']}"
                        f"（显式给 --allow-equal 才放行）")
        if cur < min_from:
            errs.append(f"当前版本 {current_version} 低于可升级下限 {man['min_from_version']}"
                        f"（需先升级到 {man['min_from_version']} 或更高）")
    return errs


# ─────────────────────────── native 文件后端仿真 ───────────────────────────

SLOTS = ("A", "B")


def _other(slot: str) -> str:
    return "B" if slot == "A" else "A"


class NativeState:
    """状态目录：meta.json（槽版本/状态/待试运行）+ slot_A.bin / slot_B.bin。"""

    def __init__(self, root):
        self.root = pathlib.Path(root)
        self.root.mkdir(parents=True, exist_ok=True)

    # ── 读写 meta ──
    def meta(self) -> dict:
        p = self.root / "meta.json"
        if not p.is_file():
            return {"active": None, "pending": None,
                    "slots": {s: {"state": "empty", "version": None, "sha256": None, "size": 0}
                              for s in SLOTS}}
        return json.loads(p.read_text(encoding="utf-8"))

    def save(self, m: dict) -> None:
        tmp = self.root / "meta.json.tmp"
        tmp.write_text(json.dumps(m, ensure_ascii=False, indent=1, sort_keys=True),
                       encoding="utf-8")
        os.replace(tmp, self.root / "meta.json")

    def slot_path(self, slot: str) -> pathlib.Path:
        return self.root / f"slot_{slot}.bin"

    def active_version(self) -> str | None:
        m = self.meta()
        a = m.get("active")
        return m["slots"][a]["version"] if a else None

    def read_active(self) -> bytes | None:
        m = self.meta()
        a = m.get("active")
        if not a or not self.slot_path(a).is_file():
            return None
        return self.slot_path(a).read_bytes()

    # ── 状态机（对齐 C ota.c）──
    def install(self, man: dict, images: dict, *, hw: str | None = None,
                key: bytes | None = None, allow_unsigned: bool = False,
                allow_downgrade: bool = False, allow_equal: bool = False) -> dict:
        """下载校验 → 写入非活动槽 → 标记 PENDING。返回 {slot, version}。"""
        cur = self.active_version()
        errs = verify_manifest(man, images=images, hw=hw, current_version=cur, key=key,
                               allow_unsigned=allow_unsigned,
                               allow_downgrade=allow_downgrade, allow_equal=allow_equal)
        if errs:
            raise OtaError("；".join(errs))

        arts = man["artifacts"]
        if len(arts) != 1:
            raise OtaError(f"native 仿真只接受单镜像清单（实为 {len(arts)} 个 artifact）")
        name = arts[0]["name"]
        blob = images[name]
        if isinstance(blob, (str, pathlib.Path)):
            blob = pathlib.Path(blob).read_bytes()

        m = self.meta()
        target = _other(m["active"]) if m.get("active") else "A"
        # 擦除目标槽（先写临时文件再原子替换 = 写坏也不会破坏活动槽）
        tmp = self.root / f"slot_{target}.bin.tmp"
        tmp.write_bytes(blob)
        os.replace(tmp, self.slot_path(target))

        m["slots"][target] = {
            "state": "pending", "version": man["version"],
            "sha256": arts[0]["sha256"], "size": len(blob),
        }
        m["pending"] = {"slot": target, "version": man["version"], "attempts": 0}
        self.save(m)
        return {"slot": target, "version": man["version"]}

    def boot(self, confirm: bool = False) -> dict:
        """开机判定：pending 首次 → TRIAL（attacks+1）；未确认再启动 → 作废回滚；confirm → CONFIRMED。"""
        m = self.meta()
        pend = m.get("pending")
        if not pend:
            return {"result": "normal", "active": m.get("active"),
                    "version": m["slots"][m["active"]]["version"] if m.get("active") else None}

        slot = pend["slot"]
        if m["slots"][slot]["state"] != "pending":
            m["pending"] = None
            self.save(m)
            return {"result": "normal", "active": m.get("active"),
                    "version": m["slots"][m["active"]]["version"] if m.get("active") else None}

        if pend.get("attempts", 0) >= 1:
            # 试运行后未确认又启动 → 回滚：作废候选槽，活动槽保持旧的
            sp = self.slot_path(slot)
            if sp.is_file():
                sp.unlink()
            m["slots"][slot] = {"state": "empty", "version": None, "sha256": None, "size": 0}
            m["pending"] = None
            # 活动槽回到"另一槽"（旧的已确认槽）；没有就置空
            old_slot = _other(slot)
            m["active"] = old_slot if m["slots"][old_slot]["state"] == "confirmed" else None
            self.save(m)
            a = m.get("active")
            return {"result": "rollback", "active": a,
                    "version": m["slots"][a]["version"] if a else None}

        pend["attempts"] = pend.get("attempts", 0) + 1
        m["pending"] = pend
        m["active"] = slot
        if confirm:
            m["slots"][slot]["state"] = "confirmed"
            m["pending"] = None
            self.save(m)
            return {"result": "trial-confirmed", "active": slot,
                    "version": m["slots"][slot]["version"]}
        self.save(m)
        return {"result": "trial", "active": slot, "version": m["slots"][slot]["version"]}

    def confirm(self) -> dict:
        """试运行自检通过：把当前活动槽（PENDING）转 CONFIRMED 并清 pending。"""
        m = self.meta()
        a = m.get("active")
        if not a:
            raise OtaError("没有活动槽可确认")
        if m["slots"][a]["state"] == "pending":
            m["slots"][a]["state"] = "confirmed"
        m["pending"] = None
        self.save(m)
        return {"active": a, "version": m["slots"][a]["version"]}
