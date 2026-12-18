# -*- coding: utf-8 -*-
"""
project.py —— 单一配置载体 `config/project.yaml`（V0.9 / V9-37）

为什么合并成一份（立项报告 §10.2 / §15 已拍板）：
  V0.8 之前「选组件」在 config/components-*.yaml，「选子系统集」在
  -DEOS_SUBSYSTEMS，「选板/目标」在 CMake 预设与命令行 —— 三处各说各话，
  使用者裁剪时手写三份且互相约束（demo 需要 runtime+hardware 等）没人校验。
  现在唯一载体是 config/project.yaml：

    target: native | freertos | freertos_posix | zephyr | esp32
    board:  board/targets/<board>.yaml 的名字
    rtos:   posix | freertos | zephyr（由 target 推导，写错即校验失败）
    subsystems: [core-base, runtime, hardware, enhanced]
    components: { <组件名>: { <参数覆盖> } }
    app: demo | min（apps/<app>）

  旧 config/components-*.yaml 保留为兼容读取（resolve_components.py --config 仍认）。

规则唯一真值：
  组件闭包/能力位 → eoslib.components；子系统集 → eoslib.subsystems；
  板级 YAML → eoslib.board。本模块只做「组合 + 交叉校验 + 生成」。
"""

from __future__ import annotations

import pathlib

from . import ROOT
from . import board as boardlib
from . import components as complib
from . import subsystems as sublib
from .yamlmini import load_yaml, load_yaml_text

PROJECT_PATH = ROOT / "config" / "project.yaml"
SCHEMA = 1

# target → rtos 实现（与顶层 CMakeLists 的 OS_TARGET 分支一致；esp32 是 ESP-IDF 工程）
TARGET_RTOS = {
    "native": "posix",
    "freertos": "freertos",
    "freertos_posix": "freertos",
    "zephyr": "zephyr",
    "esp32": "freertos",
}
TARGETS = list(TARGET_RTOS)
RTOS_NAMES = ["posix", "freertos", "zephyr"]


def list_apps() -> list:
    d = ROOT / "apps"
    if not d.is_dir():
        return []
    return sorted(p.name for p in d.iterdir() if p.is_dir())


def default_project() -> dict:
    """首次启动 / 没有 project.yaml 时的全量默认配置（等价 V0.8 全量产品档）。"""
    pkgs, _ = complib.load_bundles()
    sets, _ = sublib.load_sets()
    comps = {name: {} for name in sorted(pkgs)}
    return {
        "schema": SCHEMA,
        "target": "native",
        "board": "host",
        "rtos": TARGET_RTOS["native"],
        "subsystems": list(sublib.ALL_SETS),
        "members": sublib.all_members(sets),
        "components": comps,
        "app": "demo",
    }


def ensure_project(path: pathlib.Path | None = None) -> tuple[dict, pathlib.Path, bool]:
    """读配置；不存在则给出默认全量配置（不落盘，由调用方决定是否保存）。
    返回 (proj, path, existed)。
    """
    p = pathlib.Path(path) if path else PROJECT_PATH
    existed = p.is_file()
    if existed:
        proj, errs = load_project(p)
        if errs:
            raise SystemExit("配置无法读取：\n  ✘ " + "\n  ✘ ".join(errs))
        return proj, p, True
    return default_project(), p, False


def _norm(proj: dict) -> dict:
    out = dict(proj)
    out["schema"] = int(out.get("schema") or SCHEMA)
    out["target"] = str(out.get("target") or "native")
    out["board"] = str(out.get("board") or "host")
    out["rtos"] = str(out.get("rtos") or TARGET_RTOS.get(out["target"], "posix"))
    raw_sub = out.get("subsystems")
    out["subsystems"] = sublib.normalize_enable(raw_sub)
    raw_mem = out.get("members")
    out["members"] = raw_mem if isinstance(raw_mem, dict) else {}
    raw_comp = out.get("components")
    comps: dict = {}
    if isinstance(raw_comp, dict):
        for k, v in raw_comp.items():
            if isinstance(v, dict):
                comps[str(k)] = v
            else:
                # 兼容手写 `kv: {}` 在无 pyyaml 时的 mini 解析结果（"{}" 字符串 / None）
                comps[str(k)] = {}
    elif isinstance(raw_comp, (list, tuple)):
        for k in raw_comp:
            comps[str(k)] = {}
    out["components"] = comps
    out["app"] = str(out.get("app") or "demo")
    return out


def load_project(path: pathlib.Path | None = None) -> tuple[dict, list]:
    """返回 (proj, errs)。空文件/格式错/缺必填字段都进 errs。"""
    p = pathlib.Path(path) if path else PROJECT_PATH
    errs: list = []
    if not p.is_file():
        return {}, [f"配置不存在：{p}"]
    try:
        data = load_yaml(p)
    except Exception as e:  # noqa: BLE001
        return {}, [f"{p.name}: YAML 解析失败（{e}）"]
    if not isinstance(data, dict):
        return {}, [f"{p.name}: 顶层必须是映射（实际 {type(data).__name__}）"]
    for k in ("target", "board", "components"):
        if k not in data:
            errs.append(f"{p.name}: 缺少必填字段 {k}")
    return _norm(data), errs


def save_project(proj: dict, path: pathlib.Path | None = None) -> pathlib.Path:
    """写回 config/project.yaml（块风格；同时可被 pyyaml 与内置 mini 解析器读取）。"""
    p = pathlib.Path(path) if path else PROJECT_PATH
    proj = _norm(proj)
    lines = [
        "# config/project.yaml —— OCEAN_eOS 唯一选配载体（V0.9）",
        "#",
        "# 字段：target 构建目标 / board 板级 / rtos RTOS 实现（由 target 决定，写错即校验失败）",
        "#       members 集内成员级选择（缺省=该集全选；core-base 成员不可裁）",
        "#       subsystems 子系统集（core-base 不可裁）/ components 组件 / app 应用入口",
        "# 生成：tools/eos trim（TUI）。规则真值在 tools/eoslib（与 resolve_*/gen_board 同源）。",
        "# 旧 config/components-*.yaml 保留兼容读取（resolve_components.py --config）。",
        f"schema: {proj['schema']}",
        f"target: {proj['target']}",
        f"board: {proj['board']}",
        f"rtos: {proj['rtos']}",
        "",
        "subsystems:",
    ]
    for s in proj["subsystems"]:
        lines.append(f"  - {s}")
    lines.append("")
    try:
        mem = members_of(proj)
    except Exception:  # noqa: BLE001
        mem = {}
    if mem:
        lines.append("members:")
        for s in sublib.ALL_SETS:
            if s not in mem:
                continue
            lines.append(f"  {s}:")
            for m in mem.get(s, []):
                lines.append(f"    - {m}")
        lines.append("")
    lines.append("components:")
    for name in sorted(proj["components"]):
        params = proj["components"][name]
        if not isinstance(params, dict) or not params:
            lines.append(f"  {name}: {{}}")
            continue
        lines.append(f"  {name}:")
        for k in sorted(params):
            lines.append(f"    {k}: {params[k]}")
    lines.append("")
    lines.append(f"app: {proj['app']}")
    lines.append("")
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text("\n".join(lines), encoding="utf-8", newline="\n")
    return p


def members_of(proj: dict) -> dict:
    """归一化成员选择：{集名: [成员名]}（缺省 = 该集全选）。"""
    sets, _ = sublib.load_sets()
    return sublib.normalize_members(proj.get("members") or None, sets)


def missing_member_deps(proj: dict) -> list:
    """返回 [ (成员, 依赖) ]（供 TUI 勾选时实时提示）。"""
    sets, _ = sublib.load_sets()
    enabled = set(proj.get("subsystems") or [])
    mem = members_of(proj)
    sel = set()
    for s in enabled:
        sel.update(mem.get(s, []))
    missing = []
    for s in enabled:
        for m in mem.get(s, []):
            for dep in sublib.MEMBER_DEPS.get(m, []):
                if dep not in sel:
                    missing.append((m, dep))
    return missing


# ─────────────────────────── 交叉校验 ───────────────────────────

def validate(proj: dict) -> tuple[list, list]:
    """返回 (errs, warns)。errs 非空则不允许保存/构建。"""
    errs: list = []
    warns: list = []
    target = proj.get("target")
    board = proj.get("board")
    rtos = proj.get("rtos")
    enabled = list(proj.get("subsystems") or [])
    sel = list((proj.get("components") or {}).keys())

    if target not in TARGET_RTOS:
        errs.append(f"target={target!r} 不合法（可选：{', '.join(TARGETS)}）")
        return errs, warns
    want_rtos = TARGET_RTOS[target]
    if rtos and rtos != want_rtos:
        errs.append(f"rtos={rtos!r} 与 target={target} 不匹配（应为 {want_rtos}）")

    # ── 板级 ──
    board_yml = None
    yml_path = boardlib.board_yaml_path(str(board))
    if not yml_path.is_file():
        errs.append(f"board={board!r} 不存在（board/targets/{board}.yaml）；可选：{', '.join(boardlib.list_boards())}")
    else:
        try:
            board_yml = load_yaml(yml_path)
        except Exception as e:  # noqa: BLE001
            errs.append(f"board/targets/{board}.yaml 解析失败：{e}")
    if isinstance(board_yml, dict):
        mcu = str(board_yml.get("mcu", "host"))
        is_host = (mcu == "host")
        is_esp = mcu.lower().startswith("esp")
        if target in ("native", "freertos_posix") and not is_host:
            errs.append(f"target={target} 需要 host 板（当前 board={board} mcu={mcu}）")
        if target in ("freertos", "zephyr") and is_host:
            errs.append(f"target={target} 需要 MCU 板，不能配 board={board}（mcu=host）")
        if target == "esp32" and not is_esp:
            errs.append(f"target=esp32 需要 ESP32 板（当前 board={board} mcu={mcu}）")
        if target != "esp32" and is_esp:
            errs.append(f"board={board} 是 ESP32 板，只能用 target=esp32（当前 target={target}）")
        if target == "esp32":
            if board != "esp32s3-yd23":
                errs.append(f"target=esp32 目前只支持 board=esp32s3-yd23（ESP-IDF 工程唯一板级，当前 {board}）")
            if set(sel) - {"log", "kv"}:
                warns.append("ESP-IDF 端口固定组件闭包 log+kv（esp32/components/eos/CMakeLists.txt "
                             "消费 config/components-min.yaml）；project.yaml 的额外组件不进入 "
                             "ESP32 固件（V9-1 范围）")
        drv = boardlib.discover_drivers()
        for e in boardlib.validate(board_yml, drv):
            errs.append(f"board/{board}.yaml: {e}")

    # ── 子系统集与成员（V0.9 增强：成员级可裁）──
    sets, serrs = sublib.load_sets()
    errs += serrs
    mem = None
    if sets:
        mem = sublib.normalize_members(proj.get("members") or None, sets)
        errs += sublib.check(sets, enabled, mem)
        _, _, ferrs = sublib.collect_files(sets, mem)
        errs += ferrs

    # ── 组件 ──
    pkgs, lerrs = complib.load_bundles()
    errs += lerrs
    if pkgs:
        complib.check_parts(errs)
        if board_yml:      # 板存在才做角色校验，否则上面已报
            cerrs, cwarns = complib.check(sel, pkgs, target, str(board),
                                          allow_missing_services=True)
            errs += cerrs
            warns += cwarns
        else:
            # 板文件不存在时仍要拦"选了不存在的组件"
            for n in sel:
                if n not in pkgs:
                    errs.append(f"选配了不存在的组件 {n!r}")

    # ── 应用入口 ──
    app = proj.get("app")
    apps = list_apps()
    if app not in apps:
        errs.append(f"app={app!r} 不存在（apps/ 下可选：{', '.join(apps) or '（无）'}）")
    elif app == "demo":
        missing = [s for s in ("runtime", "hardware") if s not in enabled]
        if missing:
            errs.append(f"app=demo 需要 subsystem 集 {' + '.join(missing)}"
                        f"（framework 依赖 runtime + hardware；裁掉后请选 app=min）")
        if mem is not None:
            # framework/ctx_ext.c 与 demo 的 Ability 直接调用这些成员：
            #   fnd_event_*（事件订阅/发布）、fnd_config_*（读配置）、fnd_timer_*（周期回调）
            demo_need = {"runtime": ["runtime", "config", "event"],
                         "hardware": ["devmgr"]}
            for st, mlist in demo_need.items():
                if st not in enabled:
                    continue
                have = mem.get(st, [])
                for m in mlist:
                    if m not in have:
                        errs.append(f"app=demo 需要 {st} 集成员 {m}"
                                    f"（framework/demo 直接调用对应该成员的 fnd_* 接口；"
                                    f"不用 demo 请切 app=min）")
    return errs, warns


# ─────────────────────────── 闭包与生成 ───────────────────────────

def closure(proj: dict) -> set:
    pkgs, _ = complib.load_bundles()
    cl, _ = complib.resolve(list((proj.get("components") or {}).keys()), pkgs)
    return cl


def closure_causes(proj: dict) -> dict:
    """组件 → 直接选中它的根组件列表（含自身）。用于 TUI 的「谁带入谁」。"""
    pkgs, _ = complib.load_bundles()
    sel = list((proj.get("components") or {}).keys())
    causes: dict[str, list] = {}
    for s in sel:
        if s not in pkgs:
            continue
        cl, _ = complib.resolve([s], pkgs)
        for c in cl:
            causes.setdefault(c, [])
            if s != c and s not in causes[c]:
                causes[c].append(s)
    return causes


def generate(proj: dict, gen_dir: pathlib.Path | None = None,
             conf_path: pathlib.Path | None = None,
             write_board: bool = True) -> list:
    """按配置生成 build/gen/{components,subsystems}.cmake + config_*.h（+ board/gen）。"""
    proj = _norm(proj)
    gdir = pathlib.Path(gen_dir) if gen_dir else ROOT / "build" / "gen"
    gdir.mkdir(parents=True, exist_ok=True)
    conf = pathlib.Path(conf_path) if conf_path else PROJECT_PATH

    pkgs, lerrs = complib.load_bundles()
    if lerrs:
        raise SystemExit("读 bundle.json 失败：\n  ✘ " + "\n  ✘ ".join(lerrs))
    sel = list(proj["components"].keys())
    cl, rerrs = complib.resolve(sel, pkgs)
    if rerrs:
        raise SystemExit("组件闭包解析失败：\n  ✘ " + "\n  ✘ ".join(rerrs))

    files = []
    comp_cmake = gdir / "components.cmake"
    complib.emit_cmake(comp_cmake, cl, pkgs, proj["target"], proj["board"], conf)
    files.append(comp_cmake)
    complib.emit_headers(gdir, cl, pkgs)
    files += [gdir / "config_components.h", gdir / "config_options.h"]

    sets, serrs = sublib.load_sets()
    if serrs:
        raise SystemExit("读 subsystem 清单失败：\n  ✘ " + "\n  ✘ ".join(serrs))
    mem = sublib.normalize_members(proj.get("members") or None, sets)
    _, by_set, ferrs = sublib.collect_files(sets, mem)
    if ferrs:
        raise SystemExit("子系统集源文件归属有错：\n  ✘ " + "\n  ✘ ".join(ferrs))
    sub_cmake = gdir / "subsystems.cmake"
    sublib.emit_cmake(sub_cmake, sets, by_set, proj["subsystems"], mem)
    files.append(sub_cmake)

    if write_board:
        board_yml = boardlib.load_board(proj["board"])
        drv = boardlib.discover_drivers()
        berrs = boardlib.validate(board_yml, drv)
        if berrs:
            raise SystemExit("板级 YAML 校验失败：\n  ✘ " + "\n  ✘ ".join(berrs))
        boardlib.build(board_yml, drv, boardlib.GEN_DIR)
        files += [boardlib.GEN_DIR / "board.h", boardlib.GEN_DIR / "board_devices.c"]
    return files


def cmake_cache_args(proj: dict, conf_path: pathlib.Path | None = None) -> list:
    """把 project.yaml 翻成顶层 CMake 的缓存参数（eos build 用）。

    conf_path 必须与实际读取的配置一致（`eos build --config x.yaml` 时不能写死
    config/project.yaml —— 否则生成物与 CMake 选的组件闭包不是同一份）。
    """
    proj = _norm(proj)
    demo = "ON" if proj["app"] == "demo" else "OFF"
    conf = pathlib.Path(conf_path) if conf_path else PROJECT_PATH
    try:
        conf_s = conf.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        conf_s = str(conf.resolve())
    return [
        f"-DOS_TARGET={proj['target']}",
        f"-DBOARD={proj['board']}",
        f"-DEOS_COMPONENTS_FILE={conf_s}",
        f"-DEOS_SUBSYSTEMS={','.join(proj['subsystems'])}",
        f"-DEOS_APP_DEMO={demo}",
    ]
