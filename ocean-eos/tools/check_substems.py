#!/usr/bin/env python3
"""check_substems.py —— 子系统清单、分段、源文件归属与跨集引用的一致性校验

校验六件事：
  1. samgr_ids.h 里每个 SA_ID_* 都在 subsystems/*.json 里登记了恰好一次
     —— 防止"加了服务但没说它属于哪一集"
  2. json 里引用的符号必须真的存在于 samgr_ids.h
     —— 防止"清单里写了但头文件没有"
  3. 恰好一个集 required=true，且必须是 core-base
     —— 核心底座不可裁剪，这条不能靠人记
  4. 每个 SA ID 的数值落在它所属集声明的段内
     （core 0x00xx / runtime 0x01xx / hardware 0x02xx / enhanced 0x03xx）
  5. 源文件归属完整：foundation/src 下每个 .c 都必须被某个集声明，且只被一个集声明
     —— 漏一个就是链接期 undefined reference，而报错信息指不回配置文件。
     这条与 resolve_subsystems.py 共用同一份解析（那份清单是构建的唯一真值）。
  6. D2：子系统实现文件不得 include 另一个集的私有头（胶水文件豁免）

不做的事（写清楚，免得误以为它管了）：
  · 不校验运行期注册 —— 本脚本只管"ID 有没有登记到某个集"，
    不管"运行时谁注册了它、用 register_ready 还是 AUTO"
  · 不校验体积预算 —— budget 字段是目标值，实测在 verify_all 的 S3
  · D2 只查 include 层面，不查符号级引用 —— 跨集符号引用靠 subsys_matrix.sh
    的四档构建暴露（能编过但语义越权，静态查不出来）

用法：
  python tools/check_substems.py
  python tools/check_substems.py --quiet
退出码：0 全部一致；1 有不一致
"""

from __future__ import annotations

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
IDS_H = ROOT / "foundation" / "include" / "samgr_ids.h"
SUBS_DIR = ROOT / "foundation" / "subsystems"
SRC_DIR = ROOT / "foundation" / "src"

# 集 → ID 段上界（与 samgr_ids.h 的 SEG_*_HI 对应）
SEG_MAX = {
    "core-base": 0x00FF,
    "runtime": 0x01FF,
    "hardware": 0x02FF,
    "enhanced": 0x03FF,
}

# ── D2：跨集 include 检查的边界表 ──
# 只列"某集私有"的头。没列进来的一律视为公共契约（samgr.h / fnd_err.h /
# fnd_task.h / fnd_devio.h / eos_subsys.h / fnd_boot.h …），任何集都可以引。
# 为什么不反过来列白名单：公共头会持续增加（每加一个通用设施就多一个），
# 列"私有"是收敛的，列"公共"是发散的 —— 后者每周都要改。
PRIVATE_HDR = {
    "fnd_timer.h":  "runtime",
    "fnd_config.h": "runtime",
    "fnd_event.h":  "runtime",
    "fnd_topics.h": "runtime",
    "fnd_devmgr.h": "hardware",
    "fnd_net.h":    "hardware",
    "sensor.h":     "hardware",
    "dist.h":       "enhanced",
    "gui.h":        "enhanced",
    "audio.h":      "enhanced",
}

# 胶水文件：职责就是"把各集粘起来"，跨集引用是它的工作内容，不是违规。
# svc_reg.c 登记各集的服务；bringup.c 按阶段调各子系统的 init；
# app_model.c 把设备角色注入应用。要求它们不跨集，等于要求它们不存在。
GLUE = {"svc_reg.c", "bringup.c", "lifecycle.c", "ability_mgr.c", "app_model.c"}


def parse_ids() -> dict[str, int]:
    text = IDS_H.read_text(encoding="utf-8")
    ids: dict[str, int] = {}
    for m in re.finditer(r"#define\s+(SA_ID_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+)", text):
        sym = m.group(1)
        if sym.startswith("SA_ID_SEG_"):
            continue          # 段界常量，不是服务 ID
        ids[sym] = int(m.group(2), 16)
    return ids


def load_sets() -> dict[str, dict]:
    out: dict[str, dict] = {}
    for f in sorted(SUBS_DIR.glob("*.json")):
        data = json.loads(f.read_text(encoding="utf-8"))
        out[data["set"]] = data
    return out


def _includes(path: pathlib.Path) -> list[tuple[str, bool]]:
    """抽取 #include "x"，并标出它是否落在 EOS_SUB_* 条件块内。

    为什么要看条件块：跨集引用本身没错，错的是**无条件**跨集引用。
    `#if EOS_SUB_HARDWARE / #include "fnd_devmgr.h" / #endif` 正是裁剪该有的
    写法 —— 裁掉 hardware 时这行会被预处理器整段剔掉；而无条件 include 会让
    core-base 永远拖着 hardware 走，那就不叫可裁剪了。
    """
    out: list[tuple[str, bool]] = []
    guard: list[bool] = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        s = line.strip()
        if s.startswith("#if"):
            guard.append("EOS_SUB_" in s)
        elif s.startswith("#endif"):
            if guard:
                guard.pop()
        elif s.startswith("#include"):
            m = re.match(r'#include\s+"([^"]+)"', s)
            if m:
                hdr = pathlib.PurePosixPath(m.group(1).replace("\\", "/")).name
                out.append((hdr, any(guard)))
    return out


def check_d2(owner: dict[str, str]) -> list[str]:
    """子系统实现文件不得无条件 include 另一个集的私有头。"""
    errs: list[str] = []
    for p in sorted(SRC_DIR.glob("*.c")):
        if p.name in GLUE:
            continue
        mine = owner.get(p.name)
        if mine is None:
            continue                      # 归属缺失由 collect_files 负责报
        for hdr, in_guard in _includes(p):
            theirs = PRIVATE_HDR.get(hdr)
            if theirs is None or theirs == mine:
                continue
            if in_guard:
                continue                  # 已由 EOS_SUB_* 保护，裁剪时自动剔除
            errs.append(
                f"D2: {p.name}（{mine} 集）无条件 include 了 {hdr}（{theirs} 集的私有头）；"
                f"跨集取用应走 samgr_get() / ipc，或把 include 放进 #if EOS_SUB_* 里")
    return errs


def main() -> int:
    quiet = "--quiet" in sys.argv

    if not IDS_H.exists() or not SUBS_DIR.exists():
        print("[substems] 找不到 samgr_ids.h 或 subsystems/", file=sys.stderr)
        return 1

    ids = parse_ids()
    sets = load_sets()
    errs: list[str] = []

    if not ids:
        print("[substems] samgr_ids.h 里没有抽到任何 SA_ID_*", file=sys.stderr)
        return 1
    if not sets:
        print("[substems] subsystems/ 里没有 json", file=sys.stderr)
        return 1

    # 3. required 恰好一个，且是 core-base
    required = [name for name, d in sets.items() if d.get("required") is True]
    if required != ["core-base"]:
        errs.append(f"required=true 的集必须恰好是 ['core-base']，实为 {required}")

    # 收集登记情况
    registered: dict[str, list[str]] = {}
    for set_name, data in sets.items():
        if set_name not in SEG_MAX:
            errs.append(f"未知集名 {set_name}（允许：{sorted(SEG_MAX)}）")
            continue
        for m in data.get("members", []):
            sym = m.get("symbol", "")
            if sym not in ids:
                errs.append(f"{set_name}: 引用了 samgr_ids.h 里不存在的符号 {sym}")
                continue
            registered.setdefault(sym, []).append(set_name)

            # 4. 段检查
            val = ids[sym]
            if val > SEG_MAX[set_name]:
                errs.append(
                    f"{sym}=0x{val:04X} 落在 {set_name} 集，但超出该集上界 0x{SEG_MAX[set_name]:04X}"
                )

    # 1. 每个 ID 恰好登记一次
    for sym, val in sorted(ids.items()):
        owners = registered.get(sym, [])
        if not owners:
            errs.append(f"{sym}=0x{val:04X} 未在 subsystems/*.json 登记（新加服务必须标集）")
        elif len(owners) > 1:
            errs.append(f"{sym} 被多个集登记：{owners}")

    # 5 + 6：源文件归属与跨集引用（复用构建侧同一份解析）
    sys.path.insert(0, str(ROOT / "tools"))
    owner: dict[str, str] = {}
    by_set: dict[str, list[str]] = {}
    try:
        import resolve_subsystems as rs
    except ImportError as e:          # pragma: no cover
        errs.append(f"无法加载 tools/resolve_subsystems.py（{e}）")
        rs = None

    if rs is not None:
        owner, by_set, file_errs = rs.collect_files(sets)
        errs += file_errs
        errs += rs.check(sets, list(sets))     # 全开时也必须自洽：stage / macro
        errs += check_d2(owner)

    if errs:
        print(f"[substems] {len(errs)} 处不一致：", file=sys.stderr)
        for e in errs:
            print(f"  ✘ {e}", file=sys.stderr)
        return 1

    if quiet:
        print(f"[substems] OK（{len(sets)} 集 / {len(ids)} 个 ID）")
        return 0

    total = sum(len(d.get("members", [])) for d in sets.values())
    print(f"[substems] {len(sets)} 个集 / {total} 个服务 ID / {len(owner)} 个源文件，"
          f"登记、分段、归属一致")
    for name in ("core-base", "runtime", "hardware", "enhanced"):
        d = sets[name]
        mark = "不可裁" if d.get("required") else "可裁"
        print(f"  {name:10s} {d.get('label','')}  ({mark}, "
              f"{len(d.get('members', []))} 项, stage={d.get('stage')}, "
              f"{len(by_set.get(name, []))} 个 .c)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
