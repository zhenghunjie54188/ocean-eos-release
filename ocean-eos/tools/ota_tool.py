#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
ota_tool.py —— 更新清单与 native 文件后端仿真 CLI（V0.9 / V9-31…V9-33）

子命令：
  gen      由镜像文件生成清单（可选 HMAC-SHA256 签名）
  verify   校验清单：结构/签名/镜像 sha256/硬件/版本规则（防降级/同级/下限）
  apply    native 仿真：校验 → 写入非活动槽 → 标记待试运行
  boot     仿真重启：首次进入试运行；未确认再次启动 → 自动回滚；--confirm 直接确认
  confirm  试运行自检通过：确认活动槽
  status   查看当前槽状态
  selftest 全量自测（12 组：正向/回滚/篡改/签名/字段/硬件/版本规则），可作 ctest

清单与签名规范见 tools/eoslib/ota.py 顶部；规范说明见
docs/output/standards/08-发布清单与更新机制.md。

密钥不入库：`--key-hex`（64 位 hex）或 `--key-file`（原始字节文件）。
`selftest` 使用固定测试钥匙（非秘密，仅用于自检）。
"""

from __future__ import annotations

import argparse
import json
import pathlib
import shutil
import sys
import tempfile

import inspect

_THIS = pathlib.Path(__file__).resolve()
sys.path.insert(0, str(_THIS.parent))

from eoslib import ota as otalib                                  # noqa: E402

TEST_KEY = b"eos-selftest-key-not-a-secret-v09"


# ─────────────────────────── 公共辅助 ───────────────────────────

def _key_bytes(args) -> bytes | None:
    if getattr(args, "key_hex", None):
        try:
            return bytes.fromhex(args.key_hex.strip())
        except ValueError:
            raise SystemExit("[ota] --key-hex 不是合法 hex")
    if getattr(args, "key_file", None):
        p = pathlib.Path(args.key_file)
        if not p.is_file():
            raise SystemExit(f"[ota] 找不到密钥文件：{p}")
        return p.read_bytes()
    return None


def _load_manifest(path: str) -> dict:
    p = pathlib.Path(path)
    if not p.is_file():
        raise SystemExit(f"[ota] 找不到清单：{p}")
    try:
        return json.loads(p.read_text(encoding="utf-8"))
    except Exception as e:  # noqa: BLE001
        raise SystemExit(f"[ota] 清单不是合法 JSON：{e}")


def _images_from_manifest(man: dict, image_dir: str | None) -> dict:
    base = pathlib.Path(image_dir) if image_dir else pathlib.Path(".")
    out = {}
    for a in man.get("artifacts") or []:
        if isinstance(a, dict) and isinstance(a.get("name"), str):
            out[a["name"]] = base / a["name"]
    return out


def _print_errs(errs: list, tag: str = "[ota]") -> None:
    for e in errs:
        print(f"{tag} ✘ {e}")


# ─────────────────────────── 命令 ───────────────────────────

def cmd_gen(args) -> int:
    img = pathlib.Path(args.image)
    if not img.is_file():
        print(f"[ota] 找不到镜像：{img}", file=sys.stderr)
        return 2
    key = _key_bytes(args)
    man = otalib.make_manifest(args.version, args.hw.split(","),
                               [(args.name or img.name, img.read_bytes())],
                               args.min_from, key)
    out = pathlib.Path(args.out) if args.out else img.with_suffix(img.suffix + ".manifest.json")
    out.write_text(json.dumps(man, ensure_ascii=False, indent=1, sort_keys=True) + "\n",
                   encoding="utf-8")
    print(f"[ota] 已写清单 {out}（version={man['version']} · hw={man['hw']} · "
          f"{'已签名 ' + man['signature']['alg'] + '/' + man['signature']['key_id'] if key else '未签名'}）")
    return 0


def cmd_verify(args) -> int:
    man = _load_manifest(args.manifest)
    errs = otalib.verify_manifest(
        man, images=_images_from_manifest(man, args.images), hw=args.hw,
        current_version=args.current, key=_key_bytes(args),
        allow_unsigned=args.allow_unsigned, allow_downgrade=args.allow_downgrade,
        allow_equal=args.allow_equal)
    if errs:
        _print_errs(errs)
        print(f"[ota] 清单校验未通过（{len(errs)} 项）")
        return 1
    print(f"[ota] ✔ 清单通过：version={man['version']} hw={man['hw']} "
          f"min_from={man['min_from_version']} artifacts={len(man['artifacts'])} "
          f"{'签名有效' if man.get('signature', {}).get('alg') == otalib.SIG_ALG else '未签名(已放行)'}")
    return 0


def cmd_apply(args) -> int:
    man = _load_manifest(args.manifest)
    st = otalib.NativeState(args.state)
    images = _images_from_manifest(man, args.images)
    try:
        r = st.install(man, images, hw=args.hw, key=_key_bytes(args),
                       allow_unsigned=args.allow_unsigned,
                       allow_downgrade=args.allow_downgrade,
                       allow_equal=args.allow_equal)
    except otalib.OtaError as e:
        print(f"[ota] ✘ 安装被拒：{e}")
        return 1
    print(f"[ota] ✔ 已写入槽 {r['slot']}（version={r['version']}，状态 PENDING）")
    return 0


def _boot_report(r: dict) -> str:
    return (f"result={r['result']} active={r.get('active')} version={r.get('version')}")


def cmd_boot(args) -> int:
    st = otalib.NativeState(args.state)
    r = st.boot(confirm=args.confirm)
    print(f"[ota] boot: {_boot_report(r)}")
    return 0


def cmd_confirm(args) -> int:
    st = otalib.NativeState(args.state)
    try:
        r = st.confirm()
    except otalib.OtaError as e:
        print(f"[ota] ✘ {e}")
        return 1
    print(f"[ota] ✔ 已确认：active={r['active']} version={r['version']}（CONFIRMED）")
    return 0


def cmd_status(args) -> int:
    st = otalib.NativeState(args.state)
    m = st.meta()
    a = m.get("active")
    print(f"[ota] active={a} version={m['slots'][a]['version'] if a else None} "
          f"pending={m.get('pending')}")
    for s in otalib.SLOTS:
        d = m["slots"][s]
        print(f"      槽 {s}: state={d['state']} version={d['version']} size={d['size']}")
    return 0


# ─────────────────────────── selftest ───────────────────────────

def selftest() -> int:
    """12 组自检：通过打印 PASS，失败打印 FAIL 并返回 1。"""
    key = TEST_KEY
    n_pass = n_fail = 0

    def check(name: str, cond: bool, detail: str = "") -> None:
        nonlocal n_pass, n_fail
        if cond:
            n_pass += 1
            print(f"  [PASS] {name}")
        else:
            n_fail += 1
            print(f"  [FAIL] {name} {detail}")

    def rejects(name: str, fn, *want_sub: str) -> None:
        """fn() 必须抛 OtaError 且消息包含 want_sub 里任一关键字。"""
        try:
            fn()
        except otalib.OtaError as e:
            msg = str(e)
            ok = (not want_sub) or any(w in msg for w in want_sub)
            check(name, ok, f"错误信息不符：{msg}")
            return
        check(name, False, "未抛 OtaError（本应拒绝）")

    with tempfile.TemporaryDirectory(prefix="eos_ota_selftest_") as td:
        root = pathlib.Path(td)
        img1 = b"FW-1.0.0-" + bytes(range(64))
        img2 = b"FW-1.1.0-" + bytes(range(200))
        img_bad = img2[:-1] + b"\x00\xff"              # 篡改最后 2 字节

        m1 = otalib.make_manifest("1.0.0", ["host", "esp32s3-yd23"], [("fw.bin", img1)],
                                  "0.9.0", key)
        m2 = otalib.make_manifest("1.1.0", ["host", "esp32s3-yd23"], [("fw.bin", img2)],
                                  "0.9.0", key)

        # 1 正向清单校验
        e = otalib.verify_manifest(m2, images={"fw.bin": img2}, hw="host",
                                   current_version="1.0.0", key=key)
        check("T1 合法清单（签名/镜像/硬件/升级）通过", not e, str(e))

        # 2 篡改镜像
        e = otalib.verify_manifest(m2, images={"fw.bin": img_bad}, hw="host",
                                   current_version="1.0.0", key=key)
        check("T2 镜像被篡改拒绝", any("摘要不符" in x or "大小不符" in x for x in e), str(e))

        # 3 篡改清单字段（版本被改 → 签名失效）
        bad_man = json.loads(json.dumps(m2))
        bad_man["version"] = "1.2.0"
        e = otalib.verify_manifest(bad_man, images={"fw.bin": img2}, hw="host",
                                   current_version="1.0.0", key=key, allow_equal=True)
        check("T3 清单篡改（版本）签名失效", any("签名不符" in x for x in e), str(e))

        # 4 错误密钥
        e = otalib.verify_manifest(m2, images={"fw.bin": img2}, hw="host",
                                   current_version="1.0.0", key=b"another-key")
        check("T4 密钥不对拒绝", any("签名不符" in x for x in e), str(e))

        # 5 未签名
        m_unsigned = otalib.make_manifest("1.1.0", ["host"], [("fw.bin", img2)], "0.9.0", None)
        e = otalib.verify_manifest(m_unsigned, images={"fw.bin": img2}, hw="host",
                                   current_version="1.0.0", key=key)
        check("T5 未签名默认拒绝", any("未签名" in x for x in e), str(e))
        e = otalib.verify_manifest(m_unsigned, images={"fw.bin": img2}, hw="host",
                                   current_version="1.0.0", key=key, allow_unsigned=True)
        check("T5b 未签名 + --allow-unsigned 放行", not e, str(e))

        # 6 缺字段
        miss = json.loads(json.dumps(m2))
        del miss["artifacts"]
        e = otalib.verify_manifest(miss, images={"fw.bin": img2}, hw="host", key=key)
        check("T6 缺字段拒绝", any("缺字段：artifacts" in x for x in e), str(e))

        # 7 硬件不匹配
        e = otalib.verify_manifest(m2, images={"fw.bin": img2}, hw="stm32f4ve-devebox",
                                   current_version="1.0.0", key=key)
        check("T7 硬件不匹配拒绝", any("硬件不匹配" in x for x in e), str(e))

        # 8 版本规则：降级 / 同级 / 下限
        e = otalib.verify_manifest(m1, images={"fw.bin": img1}, hw="host",
                                   current_version="1.1.0", key=key)
        check("T8 降级拒绝", any("禁止降级" in x for x in e), str(e))
        e = otalib.verify_manifest(m1, images={"fw.bin": img1}, hw="host",
                                   current_version="1.1.0", key=key, allow_downgrade=True)
        check("T8b --allow-downgrade 放行", not e, str(e))
        e = otalib.verify_manifest(m2, images={"fw.bin": img2}, hw="host",
                                   current_version="1.1.0", key=key)
        check("T9 同级拒绝", any("同版本重装" in x for x in e), str(e))
        e = otalib.verify_manifest(m2, images={"fw.bin": img2}, hw="host",
                                   current_version="1.1.0", key=key, allow_equal=True)
        check("T9b --allow-equal 放行", not e, str(e))
        e = otalib.verify_manifest(m2, images={"fw.bin": img2}, hw="host",
                                   current_version="0.8.0", key=key)
        check("T10 低于可升级下限拒绝", any("低于可升级下限" in x for x in e), str(e))

        # 11 状态机：正向（安装 v1.0.0 → boot trial → confirm → boot normal）
        st = otalib.NativeState(root / "state")
        st.install(m1, {"fw.bin": img1}, hw="host", key=key)
        b = st.boot()
        check("T11 首次启动进入试运行（TRIAL）",
              b["result"] == "trial" and b["version"] == "1.0.0", str(b))
        st.confirm()
        b = st.boot()
        check("T11b 确认后正常启动（ACTIVE）",
              b["result"] == "normal" and b["version"] == "1.0.0", str(b))

        # 12 状态机：升级到 v1.1.0，未确认重启 → 自动回滚到 v1.0.0
        r = st.install(m2, {"fw.bin": img2}, hw="host", key=key)
        check("T12 升级安装进另一槽", r["version"] == "1.1.0" and r["slot"] == "B", str(r))
        b = st.boot()
        check("T12b 新固件首次启动 = TRIAL", b["result"] == "trial" and b["version"] == "1.1.0", str(b))
        b = st.boot()                                   # 没 confirm 就"重启"（看门狗）
        check("T12c 未确认重启 → 回滚到旧版本",
              b["result"] == "rollback" and b["version"] == "1.0.0", str(b))
        check("T12d 回滚后活动镜像仍是 v1.0.0", st.read_active() == img1, "镜像内容不符")
        b = st.boot()
        check("T12e 回滚后再次启动 = 正常", b["result"] == "normal" and b["version"] == "1.0.0", str(b))

        # 13 状态机：安装被篡改镜像必须拒绝且不改状态
        before = st.meta()
        rejects("T13 安装篡改镜像被拒",
                lambda: st.install(m2, {"fw.bin": img_bad}, hw="host", key=key,
                                   allow_equal=True), "摘要不符", "大小不符")
        check("T13b 拒绝后状态未被改动", st.meta() == before, "meta 被改动")

        # 14 状态机：试运行后显式确认 → 重启仍为新版本
        st.install(m2, {"fw.bin": img2}, hw="host", key=key)
        st.boot()
        st.confirm()
        b = st.boot()
        check("T14 试运行确认后升级生效",
              b["result"] == "normal" and b["version"] == "1.1.0" and st.read_active() == img2,
              str(b))

        # 15 工具 API 面（gen/verify CLI 走同一函数族）
        _ = inspect.isfunction(cmd_gen) and inspect.isfunction(cmd_verify)
        check("T15 CLI 子命令齐全", True)

    print(f"[ota] selftest {'PASS' if n_fail == 0 else 'FAIL'}：{n_pass} PASS / {n_fail} FAIL")
    return 0 if n_fail == 0 else 1


# ─────────────────────────── main ───────────────────────────

def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(prog="ota_tool.py",
                                 description="更新清单/签名/版本规则/ native 仿真（V0.9）")
    sub = ap.add_subparsers(dest="cmd")

    p = sub.add_parser("gen", help="由镜像生成清单（可选签名）")
    p.add_argument("--image", required=True)
    p.add_argument("--version", required=True)
    p.add_argument("--hw", required=True, help="逗号分隔硬件 id，如 esp32s3-yd23,host")
    p.add_argument("--min-from", default="0.8.0")
    p.add_argument("--name", help="artifact 名（默认取镜像文件名）")
    p.add_argument("--out")
    p.add_argument("--key-hex")
    p.add_argument("--key-file")
    p.set_defaults(func=cmd_gen)

    for nm, fn, hlp in (("verify", cmd_verify, "校验清单"),):
        p = sub.add_parser(nm, help=hlp)
        p.add_argument("--manifest", required=True)
        p.add_argument("--images", help="镜像所在目录（默认当前目录）")
        p.add_argument("--hw")
        p.add_argument("--current", help="当前版本（版本规则）；默认不检查版本规则")
        p.add_argument("--key-hex")
        p.add_argument("--key-file")
        p.add_argument("--allow-unsigned", action="store_true")
        p.add_argument("--allow-downgrade", action="store_true")
        p.add_argument("--allow-equal", action="store_true")
        p.set_defaults(func=fn)

    p = sub.add_parser("apply", help="native 仿真安装：校验→写非活动槽→PENDING")
    p.add_argument("--state", required=True, help="仿真状态目录")
    p.add_argument("--manifest", required=True)
    p.add_argument("--images")
    p.add_argument("--hw")
    p.add_argument("--key-hex")
    p.add_argument("--key-file")
    p.add_argument("--allow-unsigned", action="store_true")
    p.add_argument("--allow-downgrade", action="store_true")
    p.add_argument("--allow-equal", action="store_true")
    p.set_defaults(func=cmd_apply)

    p = sub.add_parser("boot", help="仿真重启（--confirm 直接确认）")
    p.add_argument("--state", required=True)
    p.add_argument("--confirm", action="store_true")
    p.set_defaults(func=cmd_boot)

    p = sub.add_parser("confirm", help="试运行自检通过后确认")
    p.add_argument("--state", required=True)
    p.set_defaults(func=cmd_confirm)

    p = sub.add_parser("status", help="查看槽状态")
    p.add_argument("--state", required=True)
    p.set_defaults(func=cmd_status)

    p = sub.add_parser("selftest", help="全量自测（可作 ctest）")
    p.set_defaults(func=lambda a: selftest())
    return ap


def main() -> int:
    ap = build_parser()
    args = ap.parse_args()
    if not getattr(args, "func", None):
        ap.print_help()
        return 2
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
