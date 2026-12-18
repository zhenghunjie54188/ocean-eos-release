# -*- coding: utf-8 -*-
"""
api_index.py —— 裁剪闭包驱动的 API 索引（V0.9 / V9-38，含 V9-30 冻结基线同源）

回答的问题：
  裁剪之后，哪些 API 还能用？
  未启用的分组要启用什么、代价多少？
  `eos api <关键字>` 直接给出签名 + Doxygen 注释，不用人肉翻手册。

分类沿用 Doxygen `@ingroup`（group_osal / group_hdf_* / group_fnd_svc /
group_comp_<name> …），不新造分类体系：
  - 每个公共头在头注释里声明 `@ingroup group_xxx`（`check_api.py` 门禁强制）
  - 组与「组件 / 子系统集 / 框架层 / 常驻层」一一映射
  - 可用性由 config/project.yaml 的组件闭包 + 子系统集 + app 推导

产物：build/gen/api_index.json
"""

from __future__ import annotations

import json
import pathlib
import re
from datetime import date

from . import ROOT
from . import board as boardlib
from . import components as complib
from . import project as projlib
from . import subsystems as sublib

INDEX_PATH = ROOT / "build" / "gen" / "api_index.json"

# ── 组定义：group → (标题, 需求, 备注) ───────────────────────────
# 需求 kind:
#   always     常驻（内核/驱动/工具链层）
#   subsystem  需要某个子系统集（foundation/subsystems/*.json）
#   component  需要某个组件（components/ 闭包；关闭时编也编不进去）
#   framework  需要业务框架层（app=demo → EOS_FRAMEWORK=ON）

GROUP_DEFS = {
    "group_osal": ("内核抽象层 KAL（5 能力域）", {"kind": "always"}, None),
    "group_kernel": ("内核支撑件（utils/security/diag/trace/cpup/backtrace）", {"kind": "always"}, None),
    "group_hdf_core": ("HDI · 核心类型与版本", {"kind": "always"}, None),
    "group_hdf_gpio": ("HDI · GPIO 服务契约", {"kind": "always"}, None),
    "group_hdf_i2c": ("HDI · I2C 服务契约", {"kind": "always"}, None),
    "group_hdf_spi": ("HDI · SPI 服务契约", {"kind": "always"}, None),
    "group_hdf_uart": ("HDI · UART 服务契约", {"kind": "always"}, None),
    "group_hdf_pwm": ("HDI · PWM 服务契约", {"kind": "always"}, None),
    "group_hdf_adc": ("HDI · ADC 服务契约", {"kind": "always"}, None),
    "group_hdf_flash": ("HDI · Flash 服务契约", {"kind": "always"}, None),
    "group_hdf_sensor": ("HDI · Sensor 服务契约", {"kind": "always"}, None),
    "group_hdf_led": ("HDI · LED 服务契约", {"kind": "always"}, None),
    "group_hdf_display": ("HDI · Display 服务契约", {"kind": "always"}, None),
    "group_hdf_audio": ("HDI · Audio 服务契约", {"kind": "always"}, None),
    "group_driver_fw": ("驱动框架 / PAL / 驱动侧 OSAL", {"kind": "always"}, None),
    "group_fnd_core": ("Foundation · 核心底座（samgr/ipc/task/err/cap/ability）",
                       {"kind": "subsystem", "name": "core-base"}, None),
    "group_fnd_svc": ("Foundation · 基础运行服务（timer/config/event）",
                      {"kind": "subsystem", "name": "runtime"}, None),
    "group_fnd_hw": ("Foundation · 硬件服务（devmgr/devio/net/sensor）",
                     {"kind": "subsystem", "name": "hardware"}, None),
    "group_fnd_enh": ("Foundation · 增强服务（gui/audio/dist）",
                      {"kind": "subsystem", "name": "enhanced"}, None),
    "group_framework": ("业务框架层（ability/app/want/launcher/svc）",
                        {"kind": "framework", "name": "framework"}, None),
    "group_comp_log": ("组件 · log（分级日志）", {"kind": "component", "name": "log"}, None),
    "group_comp_kv": ("组件 · kv（键值存储）", {"kind": "component", "name": "kv"}, None),
    "group_comp_fs": ("组件 · fs（文件系统）", {"kind": "component", "name": "fs"}, None),
    "group_comp_proto": ("组件 · proto（协议帧）", {"kind": "component", "name": "proto"}, None),
    "group_comp_ota": ("组件 · ota（升级）", {"kind": "component", "name": "ota"}, None),
    "group_comp_net": ("组件 · net（lwIP 适配）", {"kind": "component", "name": "net"}, None),
}

# ── 公共头 → 分组 ────────────────────────────────────────────────
_HDF_FILE_GROUP = {
    "hdf_types.h": "group_hdf_core",
    "version.h": "group_hdf_core",
    "hdf_system_if.h": "group_hdf_core",
    "gpio_if.h": "group_hdf_gpio",
    "i2c_if.h": "group_hdf_i2c",
    "spi_if.h": "group_hdf_spi",
    "uart_if.h": "group_hdf_uart",
    "pwm_if.h": "group_hdf_pwm",
    "adc_if.h": "group_hdf_adc",
    "flash_if.h": "group_hdf_flash",
    "sensor_if.h": "group_hdf_sensor",
    "led_if.h": "group_hdf_led",
    "display_if.h": "group_hdf_display",
    "audio_if.h": "group_hdf_audio",
}

_FND_CORE = {"samgr.h", "samgr_ids.h", "ipc.h", "fnd_err.h", "fnd_cap.h", "fnd_task.h",
             "fnd_lifecycle.h", "fnd_boot.h", "eos_subsys.h", "fnd_ability.h", "fnd_app.h",
             "eos_version.h", "eos.h"}
_FND_SVC = {"fnd_timer.h", "fnd_config.h", "fnd_event.h", "fnd_topics.h", "fnd_ext.h"}
_FND_HW = {"fnd_devmgr.h", "fnd_devio.h", "fnd_net.h", "sensor.h"}
_FND_ENH = {"gui.h", "audio.h", "dist.h", "dist_link.h"}

# V0.9 增强：Foundation 头 → 成员名（成员级裁剪后按此判定可用性）
FND_HEADER_MEMBER = {
    "fnd_timer.h": "runtime",
    "fnd_config.h": "config", "fnd_ext.h": "config",
    "fnd_event.h": "event", "fnd_topics.h": "event",
    "fnd_devmgr.h": "devmgr", "fnd_devio.h": "devmgr",
    "sensor.h": "sensor",
    "gui.h": "gui", "audio.h": "audio",
    "dist.h": "dist", "dist_link.h": "dist",
}

# 公开头的扫描范围（按冻结对象 + 组件公共头 + 内核支撑头）
PUBLIC_DIRS = [
    "kernel/kal/include",
    "kernel/utils/include",
    "kernel/support/security/include",
    "driver/hdi/include",
    "driver/framework/include",
    "driver/pal/include",
    "driver/adapter/osal/include",
    "foundation/include",
    "framework/include",
]


def iter_public_headers() -> list:
    """返回 [(path, rel, group_or_None)]，按路径排序。"""
    out = []
    for d in PUBLIC_DIRS:
        base = ROOT / d
        if not base.is_dir():
            continue
        for p in sorted(base.glob("*.h")):
            rel = p.relative_to(ROOT).as_posix()
            out.append((p, rel, declared_group(p) or classify_header(rel)))
    # kernel/components/<名字>/include/*.h
    for p in sorted((ROOT / "kernel" / "components").glob("*/include/*.h")):
        rel = p.relative_to(ROOT).as_posix()
        out.append((p, rel, declared_group(p) or classify_header(rel)))
    # components/<子系统>/<组件>/include/<name>.h（不索引 arch/* 与 lwipopts.h 内部头）
    for p in sorted((ROOT / "components").glob("*/*/include/*.h")):
        if p.name == "lwipopts.h" or p.name.startswith("arch_"):
            continue
        rel = p.relative_to(ROOT).as_posix()
        out.append((p, rel, declared_group(p) or classify_header(rel)))
    return out


_INGROUP_RE = re.compile(r"@ingroup\s+(group_[A-Za-z0-9_]+)")


def declared_group(path: pathlib.Path) -> str | None:
    """读公共头顶部注释里声明的 @ingroup（Doxygen 分组，V9-38 门禁强制）。"""
    try:
        head = path.read_text(encoding="utf-8", errors="ignore")[:4000]
    except OSError:
        return None
    for m in _INGROUP_RE.finditer(head):
        return m.group(1)
    return None


def classify_header(rel: str) -> str | None:
    parts = rel.split("/")
    if rel.startswith("kernel/kal/include/"):
        return "group_osal"
    if rel.startswith(("kernel/utils/include/", "kernel/support/security/include/",
                       "kernel/components/")):
        return "group_kernel"
    if rel.startswith("driver/hdi/include/"):
        return _HDF_FILE_GROUP.get(parts[-1])
    if rel.startswith(("driver/framework/include/", "driver/pal/include/",
                       "driver/adapter/osal/include/")):
        return "group_driver_fw"
    if rel.startswith("foundation/include/"):
        n = parts[-1]
        if n in _FND_CORE:
            return "group_fnd_core"
        if n in _FND_SVC:
            return "group_fnd_svc"
        if n in _FND_HW:
            return "group_fnd_hw"
        if n in _FND_ENH:
            return "group_fnd_enh"
        return None
    if rel.startswith("framework/include/"):
        return "group_framework"
    if rel.startswith("components/"):
        # components/<子系统>/<组件>/include/<header>
        comp = parts[2]
        if comp in ("net", "fs", "kv", "log", "proto", "ota"):
            return f"group_comp_{comp}"
        return None
    return None


# ── Doxygen 注释与函数声明解析 ───────────────────────────────────

FUNC_RE = re.compile(
    r"(?m)^[ \t]*(?!typedef\b)(?!#)(?!extern\b)(?!struct\b)(?!enum\b)"
    r"([^;{}\n]*?)\b([A-Za-z_][A-Za-z0-9_]*)\s*\(([^;{}]*?)\)\s*;",
    re.S,
)
C_KEYWORDS = {"if", "while", "for", "switch", "return", "sizeof", "int", "void",
              "char", "const", "unsigned", "signed", "long", "short"}
TAG_MULTI_RE = re.compile(r"@(pre|post|isr|since|ingroup|brief|param|return|note)\b")


def strip_comments(text: str) -> str:
    """注释替换为等长空白（保留换行），下标可与原文对齐。"""
    def repl(m: re.Match) -> str:
        s = m.group(0)
        return "".join("\n" if ch == "\n" else " " for ch in s)
    text = re.sub(r"/\*.*?\*/", repl, text, flags=re.S)
    text = re.sub(r"//[^\n]*", lambda m: " " * len(m.group(0)), text)
    return text


def _brace_depth_mask(code: str) -> list:
    depths = []
    d = 0
    for ch in code:
        if ch == "{":
            depths.append(d)
            d += 1
        elif ch == "}":
            d = max(0, d - 1)
            depths.append(d)
        else:
            depths.append(d)
    return depths


def _preceding_block(raw: str, pos: int) -> str:
    head = raw[:pos].rstrip()
    if not head.endswith("*/"):
        return ""
    start = head.rfind("/*")
    if start < 0:
        return ""
    # 只认独占行的注释块：注释起始 `/*` 前面（到行首）只有空白。
    # 否则那是上一条声明的行尾注释（如 `void f(void);  /* 忙等 */`），不是下一条的说明。
    line_start = raw.rfind("\n", 0, start) + 1
    if raw[line_start:start].strip():
        return ""
    return head[start:]


def _clean_doc(block: str) -> dict:
    """把 /** ... */ 拆成 {brief, pre, post, isr, since, text}。"""
    if not block:
        return {"brief": "", "pre": "", "post": "", "isr": "", "since": "", "text": ""}
    body = block
    body = re.sub(r"^/\*\*?", "", body)
    body = re.sub(r"\*/$", "", body)
    lines = []
    for ln in body.splitlines():
        ln = ln.strip()
        if ln.startswith("*"):
            ln = ln[1:].lstrip()
        lines.append(ln)
    tags: dict = {"pre": [], "post": [], "isr": [], "since": [], "brief": []}
    brief_lines: list = []
    cur = None
    for ln in lines:
        m = TAG_MULTI_RE.match(ln)
        if m:
            cur = m.group(1)
            rest = ln[m.end():].strip()
            if cur in tags:
                if rest:
                    tags[cur].append(rest)
            continue
        if cur == "brief":
            if ln:
                tags["brief"].append(ln)
            else:
                cur = None
        elif cur in ("pre", "post", "isr", "since"):
            if ln and not ln.startswith("@"):
                tags[cur].append(ln)
            else:
                cur = None
        elif cur is None and ln and not ln.startswith("@"):
            brief_lines.append(ln)
        if ln == "":
            if cur in ("pre", "post", "isr", "since", "brief"):
                cur = None

    def join(k):
        return " ".join(x.strip() for x in tags[k] if x.strip())

    brief = join("brief") or " ".join(brief_lines[:3]).strip()
    brief = re.sub(r"\s+", " ", brief)
    text_lines = [ln for ln in lines if ln and not ln.startswith("@")]
    return {
        "brief": brief,
        "pre": join("pre"),
        "post": join("post"),
        "isr": join("isr"),
        "since": join("since"),
        "text": "\n".join(text_lines[:12]),
    }


# 兼容 `#ifdef __cplusplus` 与 `#if defined(__cplusplus)`、以及中间的空行
_CPP_COND = r'#\s*if(?:def\s+__cplusplus|.*?defined\s*\(?\s*__cplusplus\s*\)?)[^\n]*\n'
_EXTERN_C_OPEN = re.compile(
    _CPP_COND + r'(?:[ \t]*\n)*\s*extern\s+"C"\s*\{\s*\n(?:[ \t]*\n)*\s*#\s*endif')
_EXTERN_C_CLOSE = re.compile(
    _CPP_COND + r'(?:[ \t]*\n)*\s*\}\s*\n(?:[ \t]*\n)*\s*#\s*endif')


def parse_header(path: pathlib.Path) -> list:
    """提取公共头里的函数声明（含签名与 Doxygen 注释要点）。"""
    raw = path.read_text(encoding="utf-8", errors="ignore")
    code = strip_comments(raw)

    def _blank(m: re.Match) -> str:
        return re.sub(r"[^\n]", " ", m.group(0))

    code = _EXTERN_C_OPEN.sub(_blank, code)
    code = _EXTERN_C_CLOSE.sub(_blank, code)
    depths = _brace_depth_mask(code)
    funcs = []
    for m in FUNC_RE.finditer(code):
        start = m.start()
        if depths[start] > 0:
            continue                       # 结构体/函数的内部成员，不是公共声明
        ret = m.group(1).strip()
        name = m.group(2)
        if not ret or "=" in ret or "(" in ret or name in C_KEYWORDS:
            continue
        sig = re.sub(r"\s+", " ", m.group(0).rstrip(";").strip())
        doc = _clean_doc(_preceding_block(raw, start))
        if not doc["brief"]:
            # 回退：同一行声明后的行尾注释（`void f(void);  /* 说明 */`）
            tail = raw[m.end(): m.end() + 240]
            tm = re.match(r"[ \t]*/\*(.*?)\*/", tail)
            if tm:
                doc["brief"] = re.sub(r"\s+", " ", tm.group(1)).strip()
        line = raw.count("\n", 0, start) + 1
        funcs.append({
            "name": name,
            "signature": sig,
            "brief": doc["brief"],
            "pre": doc["pre"],
            "post": doc["post"],
            "isr": doc["isr"],
            "since": doc["since"],
            "line": line,
        })
    return funcs


# ── 需求 → 可用性 / 启用代价 ─────────────────────────────────────

def _comp_cost(name: str, pkgs: dict) -> str:
    pkg = pkgs.get(name) or {}
    b = pkg.get("budget") or {}
    n_src = 0
    for pat in (pkg.get("sources") or []):
        if "<" in pat:
            continue
        try:
            n_src += len(list((pkg["_dir"]).glob(pat)))
        except Exception:  # noqa: BLE001
            pass
    parts = []
    if b.get("flash_kb") is not None:
        parts.append(f"~{b.get('flash_kb')} KB FLASH")
    if b.get("ram_kb") is not None:
        parts.append(f"~{b.get('ram_kb')} KB RAM")
    if n_src:
        parts.append(f"{n_src} 个源文件")
    return "，".join(parts) or "预算未登记"


def _subsys_cost(name: str, sets: dict) -> str:
    d = sets.get(name) or {}
    b = d.get("budget") or {}
    parts = []
    if b.get("flash_kb") is not None:
        parts.append(f"~{b.get('flash_kb')} KB FLASH")
    if b.get("ram_kb") is not None:
        parts.append(f"~{b.get('ram_kb')} KB RAM")
    return "，".join(parts) or "预算未登记"


def _framework_cost() -> str:
    try:
        d = json.loads((ROOT / "framework" / "bundle.json").read_text(encoding="utf-8"))
        b = d.get("budget") or {}
        parts = []
        if b.get("flash_kb") is not None:
            parts.append(f"~{b.get('flash_kb')} KB FLASH")
        if b.get("ram_kb") is not None:
            parts.append(f"~{b.get('ram_kb')} KB RAM")
        return "，".join(parts) or "预算未登记"
    except Exception:  # noqa: BLE001
        return "预算未登记"


def build_index(proj: dict, project_label: str = "config/project.yaml") -> dict:
    proj = proj if "components" in proj and isinstance(proj.get("subsystems"), list) \
        else projlib.load_project()[0]
    pkgs, _ = complib.load_bundles()
    cl, _ = complib.resolve(list((proj.get("components") or {}).keys()), pkgs)
    sets, _ = sublib.load_sets()
    enabled = set(proj.get("subsystems") or [])
    mem_sel = sublib.normalize_members(proj.get("members") or None, sets)
    enabled_members = set()
    for s in enabled:
        enabled_members.update(mem_sel.get(s, []))
    fw_on = (proj.get("app") == "demo")

    def avail_of(req: dict) -> tuple[bool, str]:
        """返回 (available, 启用代价/原因文本)。"""
        kind = req.get("kind")
        if kind == "always":
            return True, ""
        if kind == "subsystem":
            name = req["name"]
            if name in enabled:
                return True, ""
            return False, f"需启用子系统集 {name}（{_subsys_cost(name, sets)}）"
        if kind == "component":
            name = req["name"]
            if name in cl:
                return True, ""
            return False, f"需启用组件 {name}（{_comp_cost(name, pkgs)}）"
        if kind == "framework":
            if fw_on:
                return True, ""
            return False, f"需 app=demo（业务框架层，{_framework_cost()}）"
        return False, f"未知需求类型 {kind!r}"

    headers = []
    groups: dict = {}
    n_avail = 0
    for path, rel, grp in iter_public_headers():
        if grp is None or grp not in GROUP_DEFS:
            # 未登记分组的头：仍列出（gate 会拦），归到未分组，不可用
            grp = grp or "group_unmapped"
            title, req = "未登记分组（check_api 应拦）", {"kind": "never"}
        else:
            title, req, _note = GROUP_DEFS[grp]
        available, why = avail_of(req)
        if available and rel.startswith("foundation/include/"):
            m = FND_HEADER_MEMBER.get(path.name)
            if m and m not in enabled_members:
                available = False
                why = f"需启用集成员 {m}（{rel.split('/')[-1]} 所在成员已裁）"
        funcs = parse_header(path)
        if available:
            n_avail += len(funcs)
        g = groups.setdefault(grp, {
            "title": title, "available": available,
            "requires": req, "reason": why if not available else "",
            "headers": [],
        })
        g["headers"].append(rel)
        headers.append({
            "file": rel,
            "group": grp,
            "title": title,
            "available": available,
            "reason": why,
            "functions": funcs,
        })

    n_funcs = sum(len(h["functions"]) for h in headers)
    index = {
        "schema": 1,
        "generated": date.today().isoformat(),
        "project": project_label,
        "target": proj.get("target"),
        "board": proj.get("board"),
        "app": proj.get("app"),
        "closure": sorted(cl),
        "subsystems": [s for s in sublib.ALL_SETS if s in enabled],
        "framework": fw_on,
        "groups": groups,
        "headers": headers,
        "stats": {
            "headers": len(headers),
            "functions": n_funcs,
            "available_functions": n_avail,
            "groups": len(groups),
            "available_groups": sum(1 for g in groups.values() if g["available"]),
        },
    }
    return index


def write_index(index: dict, path: pathlib.Path | None = None) -> pathlib.Path:
    p = pathlib.Path(path) if path else INDEX_PATH
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(index, ensure_ascii=False, indent=1) + "\n",
                 encoding="utf-8", newline="\n")
    return p


def load_or_build(proj_path: pathlib.Path | None = None) -> dict:
    proj, p, existed = projlib.ensure_project(proj_path)
    try:
        label = p.resolve().relative_to(ROOT).as_posix()
    except ValueError:
        label = str(p)
    idx = build_index(proj, label)
    write_index(idx)
    return idx


def search(index: dict, kw: str, only_available: bool = False) -> list:
    """返回命中条目列表（函数级 + 组级）。"""
    kw_l = kw.lower().strip()
    hits = []
    for h in index["headers"]:
        if not h["available"] and only_available:
            continue
        for f in h["functions"]:
            hay = " ".join([f["name"], f["signature"], f["brief"], h["group"]]).lower()
            if kw_l in hay:
                hits.append((h, f))
    return hits


def format_hit(h: dict, f: dict) -> str:
    mark = "可用" if h["available"] else "未启用"
    lines = [f"[{mark}] {f['signature']}"]
    lines.append(f"        组：{h['group']}（{h['title']}） · 头文件：{h['file']}")
    if f.get("brief"):
        lines.append(f"        说明：{f['brief']}")
    tags = []
    if f.get("pre"):
        tags.append(f"@pre {f['pre']}")
    if f.get("post"):
        tags.append(f"@post {f['post']}")
    if f.get("isr"):
        tags.append(f"@isr {f['isr']}")
    if tags:
        lines.append("        " + " | ".join(tags))
    if not h["available"] and h.get("reason"):
        lines.append(f"        ⚠ {h['reason']}")
    return "\n".join(lines)


def format_groups(index: dict) -> str:
    lines = [f"API 索引（{index.get('project')} · target={index.get('target')} · "
             f"board={index.get('board')} · app={index.get('app')}）",
             f"闭包组件：{', '.join(index.get('closure') or []) or '（无）'}；"
             f"子系统集：{', '.join(index.get('subsystems') or []) or '（无）'}；"
             f"框架层：{'开' if index.get('framework') else '关'}",
             ""]
    for gid in sorted(index["groups"]):
        g = index["groups"][gid]
        mark = "✔" if g["available"] else "✘"
        lines.append(f"  {mark} {gid:<20} {g['title']}"
                     f"（{len(g['headers'])} 头）")
        if not g["available"] and g.get("reason"):
            lines.append(f"      └ {g['reason']}")
    st = index.get("stats", {})
    lines += ["", f"统计：{st.get('headers')} 个公共头 / {st.get('functions')} 个函数 / "
                  f"当前可用 {st.get('available_functions')} 个。"
                  f"用 `eos api <关键字>` 或 `eos api --json` 查具体 API。"]
    return "\n".join(lines)
