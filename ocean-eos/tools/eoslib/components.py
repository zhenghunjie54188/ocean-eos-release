# -*- coding: utf-8 -*-
"""
components（库）—— 组件选配解析（迁移自 tools/resolve_components.py，V9-35 库化）

规则唯一真值：CLI `tools/resolve_components.py`、CMake 配置期与 TUI 都走这里。
校验项与退出语义保持 V0.8 原样。

主要入口：
  load_bundles() -> (pkgs, errs)
  check_parts(errs)
  load_selection(conf) -> [components]     （兼容 project.yaml 与 components-*.yaml）
  resolve(sel, pkgs) -> (closure, errs)
  check(sel, pkgs, target, board, allow_missing_services=False) -> (errs, warns)
  expand_sources(name, pkg, errs) / expand_includes(name, pkg, errs)
  emit_cmake(out_file, closure, pkgs, target, board, conf)
  emit_headers(out_dir, closure, pkgs)
"""

from __future__ import annotations

import json
import pathlib

from . import ROOT
from .yamlmini import load_yaml

COMP_DIR = ROOT / "components"
# V0.9：单一配置载体改为 config/project.yaml（旧 config/components-*.yaml 兼容读取）
CONF = ROOT / "config" / "project.yaml"
BOARD_DIR = ROOT / "board" / "targets"

# 子系统取值
SUBSYSTEMS = {"kernel", "driver", "foundation", "communication", "storage", "utils", "update"}

PART_BUNDLES = {
    # ── 内核子系统（4 类：契约 / RTOS 实现 / 架构 / 扩展 + 两个支撑）──
    "kernel/kal/bundle.json":                  "kal",
    "kernel/rtos/freertos/bundle.json":        "rtos_freertos",
    "kernel/rtos/posix/bundle.json":           "rtos_posix",
    "kernel/rtos/zephyr/bundle.json":          "rtos_zephyr",
    "kernel/arch/bundle.json":                 "kernel_arch",
    "kernel/components/bundle.json":                  "kernel_components",
    "kernel/utils/bundle.json":                "kernel_utils",
    "kernel/support/bundle.json":              "kernel_support",
    # ── 驱动子系统（7 个部件）──
    "driver/framework/bundle.json":            "driver_framework",
    "driver/hdi/bundle.json":                  "driver_hdi",
    "driver/adapter/bundle.json":              "driver_adapter",
    "driver/controller/stm32f4/bundle.json":   "driver_controller_stm32f4",
    "driver/controller/host/bundle.json":      "driver_controller_host",
    "driver/peripheral/bundle.json":           "driver_peripheral",
    "driver/pal/bundle.json":                  "driver_pal",
    # ── 基础服务层 ──
    "foundation/bundle.json":                  "foundation",
}

# 各目标实际提供的能力位（与 osal_caps() 的实现保持一致）
_FREERTOS_CAPS = {"OSAL_CAP_PREEMPT", "OSAL_CAP_PRIO", "OSAL_CAP_BLOCKING",
                  "OSAL_CAP_ISR_API", "OSAL_CAP_TIMER", "OSAL_CAP_STAT"}
OSAL_CAPS = {
    "native":   {"OSAL_CAP_PREEMPT", "OSAL_CAP_BLOCKING", "OSAL_CAP_TIMER", "OSAL_CAP_STAT"},
    "freertos": _FREERTOS_CAPS,
    # freertos_posix 跑的是真实 FreeRTOS 内核，能力位与上板一致（只是跑在 Linux 上）
    "freertos_posix": _FREERTOS_CAPS,
    "zephyr":   _FREERTOS_CAPS,
    "baremetal": set(),
}

# project.yaml 的 target=esp32 在组件校验侧按 FreeRTOS 能力位看待（ESP-IDF 内置 FreeRTOS）
TARGET_CAPS_ALIAS = {"esp32": "freertos"}


def caps_target(target: str) -> str:
    return TARGET_CAPS_ALIAS.get(target, target)


# ─────────────────────────── 加载 ───────────────────────────

def load_bundles():
    """返回 (pkgs, errs)。"""
    pkgs = {}
    errs = []
    for f in sorted(COMP_DIR.glob("*/*/bundle.json")):
        try:
            d = json.loads(f.read_text(encoding="utf-8"))
        except json.JSONDecodeError as e:
            errs.append(f"{f.relative_to(ROOT)} JSON 解析失败：{e}")
            continue
        name = d.get("name")
        if not name:
            errs.append(f"{f.relative_to(ROOT)} 缺少 name")
            continue
        if f.parent.name != name:
            errs.append(
                f"{f.relative_to(ROOT)}: bundle 的 name={name!r} 与目录名 "
                f"{f.parent.name!r} 不一致（改目录/改名要同时改两处）")
            continue                      # 不登记：两套名字只会让后面每一步都错
        d["_file"] = str(f.relative_to(ROOT))
        d["_dir"] = f.parent
        pkgs[name] = d
    return pkgs, errs


def check_parts(errs: list) -> None:
    """部件级 bundle（kernel/*、driver/*、foundation）的存在性与 subsystem 字段。"""
    for rel, expect_name in PART_BUNDLES.items():
        f = ROOT / rel
        if not f.exists():
            errs.append(f"缺少部件声明 {rel}（S1：两子系统全部部件都必须有 bundle.json）")
            continue
        try:
            d = json.loads(f.read_text(encoding="utf-8"))
        except json.JSONDecodeError as e:
            errs.append(f"{rel} JSON 解析失败：{e}")
            continue
        if d.get("name") != expect_name:
            errs.append(f"{rel} 的 name 应为 {expect_name!r}，实为 {d.get('name')!r}")
        sub = d.get("subsystem")
        if sub not in SUBSYSTEMS:
            errs.append(f"{rel} 的 subsystem {sub!r} 不在 {sorted(SUBSYSTEMS)} 内")


def load_selection(conf: pathlib.Path) -> list:
    # 清单不存在必须报错，不能"猜成全选"：
    # 一个拼错的路径如果被当成全量，现象是"裁剪没生效但构建是绿的"——最难查的一类。
    if not conf.exists():
        raise SystemExit(f"[resolve] 选配清单不存在：{conf}")
    data = load_yaml(conf) or {}
    sel = data.get("components") or {}
    return list(sel.keys()) if isinstance(sel, dict) else list(sel)


def load_board_roles(board: str) -> set:
    f = BOARD_DIR / f"{board}.yaml"
    if not f.exists():
        return set()
    data = load_yaml(f) or {}
    return {d["role"] for d in (data.get("devices") or [])
            if isinstance(d, dict) and d.get("role")}


# ─────────────────────────── 校验 ───────────────────────────

def resolve(sel, pkgs):
    """依赖闭包；返回 (集合, 错误列表)"""
    errs = []
    closure = set()

    def add(name, chain):
        if name in closure:
            return
        if name not in pkgs:
            via = " → ".join(chain) if chain else "选配清单"
            errs.append(f"依赖的组件 {name!r} 不存在（被 {via} 引用）")
            return
        closure.add(name)
        for dep in (pkgs[name].get("requires", {}).get("components") or []):
            add(dep, chain + [name])

    for n in sel:
        add(n, [])
    return closure, errs


def check(sel, pkgs, target: str, board: str, allow_missing_services: bool = False):
    """返回 (errs, warns)。"""
    errs = []
    warns = []
    closure, e = resolve(sel, pkgs)
    errs += e

    caps = OSAL_CAPS.get(caps_target(target))
    if caps is None:
        errs.append(f"未知 target {target!r}（可选：{', '.join(OSAL_CAPS)}）")
        return errs, warns

    roles = load_board_roles(board)

    for name in sorted(closure):
        pkg = pkgs[name]

        # V5：能力位
        for cap in (pkg.get("requires", {}).get("osal_caps") or []):
            if cap not in caps:
                errs.append(f"{name}: 需要 {cap}，但 target={target} 不提供（编译前就该失败）")

        # V4：服务依赖必须有人提供，或板上有对应设备角色
        for svc in (pkg.get("requires", {}).get("services") or []):
            svc_name = svc.get("name") if isinstance(svc, dict) else svc
            optional = svc.get("optional", False) if isinstance(svc, dict) else False
            provided = any(
                s.get("name") == svc_name
                for other in closure
                for s in (pkgs[other].get("provides", {}).get("services") or [])
            )
            if not provided and svc_name not in roles:
                lvl = "可选" if optional else "硬依赖"
                msg = (f"{name}: 依赖服务/角色 {svc_name!r}（{lvl}），"
                       f"既无组件提供、board={board} 里也没有该角色")
                if allow_missing_services:
                    warns.append(msg + " —— 本板上该组件只编译不运行")
                else:
                    errs.append(msg)

        # bundle.json 必填字段
        for k in ("name", "version", "layer", "summary", "subsystem"):
            if not pkg.get(k):
                errs.append(f"{name}: bundle.json 缺少字段 {k}")

        # V0.4 W1：子系统字段必须与目录布局一致（components/<子系统>/<组件>）
        sub = pkg.get("subsystem")
        if sub:
            if sub not in SUBSYSTEMS:
                errs.append(f"{name}: subsystem {sub!r} 不在 {sorted(SUBSYSTEMS)} 内")
            elif pkg["_dir"].parent.name != sub:
                errs.append(
                    f"{name}: subsystem={sub!r} 与目录 {pkg['_dir'].parent.name!r} 不一致"
                    f"（{pkg['_file']}）")

    # 反向检查：声明选配了但不存在
    for n in sel:
        if n not in pkgs:
            errs.append(f"选配清单选了 {n!r}，但 components/<子系统>/ 下没有这个组件")

    return errs, warns


# ─────────────────────────── 源文件展开 ───────────────────────────

def expand_sources(name: str, pkg: dict, errs: list) -> list:
    """按 bundle.json 的 sources 展开成绝对路径。"""
    base = pkg["_dir"]
    out = []
    patterns = pkg.get("sources") or []
    if not patterns:
        errs.append(f"{name}: bundle.json 没有 sources 字段（无法参与声明式构建）")
        return out
    for pat in patterns:
        if "<" in pat:              # kernel/foundation 的模板字段不参与组件闭包
            continue
        hits = sorted(base.glob(pat))
        if not hits:
            errs.append(f"{name}: sources 模式 {pat!r} 展开为空（{pkg['_file']}）—— 声明与真实文件不符")
            continue
        for h in hits:
            if not h.is_file():
                errs.append(f"{name}: sources 命中的 {h} 不是文件")
                continue
            out.append(h)
    return out


def expand_includes(name: str, pkg: dict, errs: list) -> list:
    base = pkg["_dir"]
    out = []
    for d in (pkg.get("include_dirs") or []):
        if "<" in d:
            continue
        p = base / d
        if not p.is_dir():
            errs.append(f"{name}: include_dirs {d!r} 不存在（{pkg['_file']}）")
            continue
        out.append(p)
    return out


def _cmake_list(paths) -> str:
    return ";".join(str(p).replace("\\", "/") for p in paths)


def emit_cmake(out_file, closure, pkgs, target: str, board: str, conf) -> None:
    errs: list = []
    comp_sources, comp_includes = [], []
    net_sources, net_includes = [], []

    for n in sorted(closure):
        srcs = expand_sources(n, pkgs[n], errs)
        incs = expand_includes(n, pkgs[n], errs)
        if n == "net":
            net_sources += srcs
            net_includes += incs
        else:
            comp_sources += srcs
            comp_includes += incs

    if errs:
        raise SystemExit("[resolve] 声明展开失败：\n  ✘ " + "\n  ✘ ".join(errs))

    out_file = pathlib.Path(out_file)
    out_file.parent.mkdir(parents=True, exist_ok=True)
    try:
        conf_display = pathlib.Path(conf).resolve().relative_to(ROOT).as_posix()
    except ValueError:
        conf_display = str(conf)          # 清单放在仓库外时也能生成（不崩）
    lines = [
        "# 由 tools/resolve_components.py 生成，请勿手改。",
        f"# 选配清单={conf_display}  target={target}  board={board}",
        "",
        f'set(EOS_RESOLVED_COMPONENTS "{";".join(sorted(closure))}")',
        "",
        f'set(EOS_COMP_SOURCES "{_cmake_list(comp_sources)}")',
        f'set(EOS_COMP_INCLUDE_DIRS "{_cmake_list(comp_includes)}")',
        "",
        f'set(EOS_COMP_NET_SOURCES "{_cmake_list(net_sources)}")',
        f'set(EOS_COMP_NET_INCLUDE_DIRS "{_cmake_list(net_includes)}")',
        "",
    ]
    out_file.write_text("\n".join(lines), encoding="utf-8", newline="\n")


def emit_headers(out_dir, closure, pkgs) -> None:
    out_dir = pathlib.Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    lines = ["/* 由 tools/resolve_components.py 生成，请勿手改 */",
             "#ifndef CONFIG_COMPONENTS_H", "#define CONFIG_COMPONENTS_H", ""]
    for n in sorted(closure):
        lines.append(f"#define CONFIG_COMP_{n.upper()} 1")
    lines += ["", "#endif /* CONFIG_COMPONENTS_H */", ""]
    (out_dir / "config_components.h").write_text("\n".join(lines),
                                                 encoding="utf-8", newline="\n")

    opt = ["/* 由 tools/resolve_components.py 生成，请勿手改 */",
           "#ifndef CONFIG_OPTIONS_H", "#define CONFIG_OPTIONS_H", ""]
    for n in sorted(closure):
        for k, v in (pkgs[n].get("options") or {}).items():
            default = v.get("default") if isinstance(v, dict) else v
            opt.append(f"#ifndef {k}")
            opt.append(f"#define {k} {default}")
            opt.append("#endif")
    opt += ["", "#endif /* CONFIG_OPTIONS_H */", ""]
    (out_dir / "config_options.h").write_text("\n".join(opt),
                                              encoding="utf-8", newline="\n")
