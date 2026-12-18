# -*- coding: utf-8 -*-
"""
subsystems（库）—— 子系统集与成员解析（迁移自 tools/resolve_subsystems.py，V9-35 库化）

V0.9 增强（用户验收反馈）：从「集级」细化到**成员级**裁剪 ——
  - 集（core-base / runtime / hardware / enhanced）仍是 required/stage/macro 的承载；
  - 集内每个成员（timer/config/event、devmgr/sensor/net、gui/audio/dist …）可单独选用，
    成员选择载体是 config/project.yaml 的 `members:` 段（缺省 = 该集全选）；
  - 跨成员依赖在 MEMBER_DEPS 里显式登记，validate 时强制（缺依赖 = 配置错误，不留给链接期）；
  - 生成的 subsystems.cmake 额外给出 `EOS_MEMBER_DEFS`（EOS_MBR_<成员>=0/1），
    源码里按成员宏守卫跨成员引用（svc_reg / bringup / eos_subsys.h 兜底默认）。

规则唯一真值：CLI `tools/resolve_subsystems.py`、CMake 配置期与 TUI 都走这里。
"""

from __future__ import annotations

import json
import pathlib

from . import ROOT

FND_DIR = ROOT / "foundation"
SUBS_DIR = FND_DIR / "subsystems"
SRC_DIR = FND_DIR / "src"

# 集名 → 启动阶段。与 samgr.h 的 samgr_stage_t 一一对应，改一边必须改另一边。
SET_STAGE = {
    "core-base": 1,   # SAMGR_STAGE_SERVICE：samgr/ipc/base 必须在所有服务之前
    "runtime":   1,   # SAMGR_STAGE_SERVICE：log/config/event 是后续服务的前置
    "hardware":  2,   # SAMGR_STAGE_DEVICE：依赖设备枚举完成
    "enhanced":  3,   # SAMGR_STAGE_READY：业务与分布式
}

# 规范顺序（emit 与展示都用它，JSON 文件名顺序不参与语义）
ALL_SETS = ["core-base", "runtime", "hardware", "enhanced"]

STAGE_NAMES = {0: "EARLY", 1: "SERVICE", 2: "DEVICE", 3: "READY"}

# ── 成员级依赖（V0.9 增强）─────────────────────────────────────
# 成员名（JSON members[].name）→ 依赖的成员名列表。
# 只在"该成员被选中"时检查；依赖缺失属于配置错误（编译前就红，不等链接期）。
# 依据（逐条核对过源码引用）：
#   sensor.c  用 fnd_timer_* / fnd_event_* / fnd_devmgr_*
#   audio.c   用 fnd_timer_* / fnd_devmgr_*
#   gui.c     用 fnd_devmgr_*、display HDI
#   dist.c    用 fnd_config_*（fnd_config_get/set_u32）
#   event     只用 base（core-base 恒在，不单列）
MEMBER_DEPS = {
    "sensor": ["devmgr", "runtime", "event"],   # runtime 成员 = timer.c（定时器/看门狗）
    "audio":  ["devmgr", "runtime"],
    "gui":    ["devmgr"],
    "dist":   ["config"],
}

# 集启用时强制选中的成员（源码里在集宏下被无条件引用：cap.c / app_model.c 在
# EOS_SUB_HARDWARE 下调 fnd_devmgr_*，故 hardware 集启用就要求 devmgr 在）
SET_REQUIRED_MEMBERS = {
    "hardware": ["devmgr"],
}


def load_sets() -> tuple[dict[str, dict], list[str]]:
    sets: dict[str, dict] = {}
    errs: list[str] = []
    for f in sorted(SUBS_DIR.glob("*.json")):
        try:
            data = json.loads(f.read_text(encoding="utf-8"))
        except json.JSONDecodeError as e:
            errs.append(f"{f.name}: JSON 解析失败（{e}）")
            continue
        name = data.get("set", "")
        if not name:
            errs.append(f"{f.name}: 缺 set 字段")
            continue
        if name in sets:
            errs.append(f"集名重复：{name}")
            continue
        sets[name] = data
    return sets, errs


def set_member_names(sets: dict, set_name: str) -> list[str]:
    """该集的成员名顺序（JSON 里的 members[].name）。"""
    d = sets.get(set_name) or {}
    return [str(m.get("name")) for m in (d.get("members") or []) if m.get("name")]


def all_members(sets: dict) -> dict[str, list[str]]:
    return {s: set_member_names(sets, s) for s in ALL_SETS if s in sets}


def member_info(sets: dict, set_name: str, member: str) -> dict:
    for m in ((sets.get(set_name) or {}).get("members") or []):
        if m.get("name") == member:
            return m
    return {}


def member_src(sets: dict, set_name: str, member: str) -> list[str]:
    return list(member_info(sets, set_name, member).get("src") or [])


def normalize_members(raw, sets: dict) -> dict[str, list[str]]:
    """把 project.yaml 的 members（dict：集名→[成员名] / "all" / 缺省）规范成全量映射。"""
    out: dict[str, list[str]] = {}
    raw = raw if isinstance(raw, dict) else {}
    for s in ALL_SETS:
        if s not in sets:
            continue
        allm = set_member_names(sets, s)
        v = raw.get(s) if isinstance(raw, dict) else None
        if v is None or v == "all" or v == "":
            out[s] = list(allm)
            continue
        if isinstance(v, str):
            want = [x.strip() for x in v.split(",") if x.strip()]
        elif isinstance(v, (list, tuple)):
            want = [str(x).strip() for x in v if str(x).strip()]
        else:
            want = list(allm)
        out[s] = [m for m in allm if m in want]
        for extra in want:
            if extra not in allm and extra not in out[s]:
                out[s].append(extra)
    return out


def selected_members(sets: dict, enabled: list[str], members=None) -> list[str]:
    """已启用集下的全部已选成员名（扁平）。"""
    nm = normalize_members(members, sets) if members is not None else all_members(sets)
    out: list[str] = []
    for s in enabled:
        out.extend(nm.get(s, []))
    return out


def collect_files(sets: dict[str, dict], members=None):
    """返回 (文件→集, 集→文件列表, 错误)。

    members=None 表示全选（与 V0.8 行为完全一致）。
    源文件覆盖检查始终按 JSON 全量声明判定（被裁掉的成员文件仍须有归属声明），
    否则裁剪后会把"合法裁掉的文件"误报成漏登记。
    """
    nm = normalize_members(members, sets) if members is not None else all_members(sets)
    owner: dict[str, str] = {}
    by_set: dict[str, list[str]] = {}
    errs: list[str] = []

    declared_all: set[str] = set()
    for data in sets.values():
        for m in data.get("members", []):
            for s in (m.get("src") or []):
                declared_all.add(s)
        for s in ((data.get("always") or {}).get("src") or []):
            declared_all.add(s)

    for name, data in sets.items():
        files: list[str] = []
        want = nm.get(name) or []
        for m in data.get("members", []):
            if str(m.get("name")) not in want:
                continue
            for s in (m.get("src") or []):
                files.append(s)
        for s in ((data.get("always") or {}).get("src") or []):
            files.append(s)

        for s in files:
            if s in owner:
                errs.append(f"{s} 被 {owner[s]} 与 {name} 同时声明（一个文件只能属于一个集）")
                continue
            owner[s] = name
            if not (SRC_DIR / s).is_file():
                errs.append(f"{name}: 声明的源文件不存在 foundation/src/{s}")
        by_set[name] = files

    for p in sorted(SRC_DIR.glob("*.c")):
        if p.name not in declared_all:
            errs.append(f"foundation/src/{p.name} 未被任何子系统集声明"
                        f"（漏一个就是链接期 undefined reference）")

    return owner, by_set, errs


def check(sets: dict[str, dict], enabled: list[str], members=None) -> list[str]:
    errs: list[str] = []

    if not sets:
        return ["foundation/subsystems/ 下没有任何 json"]

    unknown = [e for e in enabled if e not in sets]
    if unknown:
        errs.append(f"未知集名 {unknown}（允许：{sorted(sets)}）")

    for name, data in sets.items():
        if data.get("required") is True and name not in enabled:
            errs.append(f"{name} 是 required=true（不可裁），不能从 --enable 里去掉")

        want = SET_STAGE.get(name)
        got = data.get("stage")
        if want is None:
            errs.append(f"未知集名 {name}（SET_STAGE 里没有），无法确定启动阶段")
        elif got != want:
            errs.append(f"{name}: json 里 stage={got}，但按 SET_STAGE 应为 {want}"
                        f"（{STAGE_NAMES.get(want, '?')}）")

        macro = data.get("macro", "")
        if not macro.startswith("EOS_SUB_"):
            errs.append(f"{name}: macro 字段必须是 EOS_SUB_ 前缀，实为 '{macro}'")

    # ── 成员级校验（V0.9 增强）──
    nm = normalize_members(members, sets) if members is not None else all_members(sets)
    if isinstance(members, dict):
        for s in members:
            if s not in sets:
                errs.append(f"members 里的集名 {s} 不存在（可选：{sorted(sets)}）")

    sel_all: list[str] = []
    for name in ALL_SETS:
        if name not in sets or name not in enabled:
            continue
        allm = set_member_names(sets, name)
        chosen = nm.get(name, [])
        for m in chosen:
            if m not in allm:
                errs.append(f"members.{name}: 未知成员 {m!r}（可选：{', '.join(allm)}）")
        if sets[name].get("required") is True and set(chosen) != set(allm):
            errs.append(f"{name} 是 required 集：其成员不可裁（需全选：{', '.join(allm)}）")
        if not chosen:
            errs.append(f"集 {name} 已启用但没有选中任何成员")
        for req_m in SET_REQUIRED_MEMBERS.get(name, []):
            if req_m not in chosen:
                errs.append(f"{name} 集启用时必须包含成员 {req_m}"
                            f"（cap/app_model 等在集宏下引用 fnd_devmgr_*）")
        sel_all.extend(chosen)

    sel_set = set(sel_all)
    for m in sel_all:
        for dep in MEMBER_DEPS.get(m, []):
            if dep not in sel_set:
                errs.append(f"成员 {m} 依赖成员 {dep}（需同时启用；见 eoslib.subsystems.MEMBER_DEPS）")

    return errs


def normalize_enable(enable) -> list[str]:
    """把 `--enable` 的取值（'all' 或 'a,b' 或 list）规范成集名列表。"""
    if enable is None:
        return list(ALL_SETS)
    if isinstance(enable, (list, tuple, set)):
        names = [str(x).strip() for x in enable if str(x).strip()]
    else:
        s = str(enable).strip()
        if s == "all" or not s:
            return list(ALL_SETS)
        names = [x.strip() for x in s.split(",") if x.strip()]
    ordered = [n for n in ALL_SETS if n in names]
    ordered += [n for n in names if n not in ALL_SETS]
    return ordered


def emit_cmake(path, sets: dict[str, dict],
               by_set: dict[str, list[str]], enabled: list[str],
               members=None) -> None:
    files: list[str] = []
    enabled_set = set(enabled)
    for name in ALL_SETS:
        if name in enabled_set and name in sets:
            files.extend(by_set.get(name, []))

    abs_files = ";".join((SRC_DIR / f).as_posix() for f in files)

    nm = normalize_members(members, sets) if members is not None else all_members(sets)

    defs = []
    cmake_bools = []
    for name in ALL_SETS:
        if name not in sets:
            continue
        defs.append(f"{sets[name]['macro']}={'1' if name in enabled_set else '0'}")
        cmake_bools.append(
            f"set(EOS_SUBSYS_{name.upper().replace('-', '_')} "
            f"{'TRUE' if name in enabled_set else 'FALSE'})")

    mbr_defs = []
    for name in ALL_SETS:
        if name not in sets:
            continue
        chosen = set(nm.get(name, []))
        for m in set_member_names(sets, name):
            on = (name in enabled_set) and (m in chosen)
            mbr_defs.append(f"EOS_MBR_{m.upper()}={'1' if on else '0'}")

    mem_txt = "; ".join(f"{s}=[{','.join(nm.get(s, []))}]" for s in ALL_SETS if s in sets)
    lines = [
        "# 由 tools/resolve_subsystems.py 生成，不要手改。",
        f"# 启用集：{','.join(enabled)}",
        f"# 成员选择：{mem_txt}",
        f'set(EOS_FND_SOURCES "{abs_files}")',
        "set(EOS_SUB_DEFS " + " ".join(defs) + ")",
        "set(EOS_MEMBER_DEFS " + " ".join(mbr_defs) + ")",
        *cmake_bools,
        "",
    ]
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines), encoding="utf-8")
