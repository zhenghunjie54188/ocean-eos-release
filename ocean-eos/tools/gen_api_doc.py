#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
gen_api_doc.py —— 生成对外《API 参考》（V0.9 / V9-30：离线可读 API 文档）

从公共头自动生成 `docs/output/developer/08-API参考.md`（不手写、不维护第二份签名）：
  - 只给「使用者」的两类接口：
      ① 上层业务 API：业务框架 + Foundation + 组件公共头（业务 / 组件开发）
      ② 驱动子系统 API：HDI 服务契约（*_ops_t / *_cfg_t / 宏）+ 器件驱动入口 / 取服务 / 延时 / 中断
    内核内部（group_osal、group_kernel）与驱动框架内部项（Host / 注册表 / 装配 / PAL / 驱动侧 OSAL）
    **不输出**；完整公共头集合仍由 api_frozen.txt / check_api.py / 07-接口冻结清单全量守护。
  - 函数签名 + 说明 + @pre/@post/@isr/@since 来自各公共头 Doxygen 注释（`parse_header`）
  - HDI 契约结构体（ops / cfg）与驱动常用宏由 `parse_structs` / `parse_macros` 提取
  - 随发布包分发（`docs/output/developer/**` 白名单）；源码仓与发布包一致

用法：
  python3 tools/gen_api_doc.py            # 打印到 stdout
  python3 tools/gen_api_doc.py --write    # 写 docs/output/developer/08-API参考.md
  python3 tools/gen_api_doc.py --check    # 门禁：磁盘文件与当前头文件生成结果一致（过期即红）
退出码：0 正常；1 过期/不一致；2 扫描失败
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

from eoslib import api_index as ai                                  # noqa: E402
from eoslib import version as verlib                                # noqa: E402

OUT = ROOT.parent / "docs" / "output" / "developer" / "08-API参考.md"

# ── 对外范围：只给「上层业务 API」与「驱动子系统 API」 ─────────────────────
UPPER_GROUPS = (
    "group_framework",
    "group_fnd_core", "group_fnd_svc", "group_fnd_hw", "group_fnd_enh",
    "group_comp_log", "group_comp_kv", "group_comp_fs",
    "group_comp_proto", "group_comp_ota", "group_comp_net",
)
DRIVER_HDI_GROUPS = (
    "group_hdf_core",
    "group_hdf_gpio", "group_hdf_i2c", "group_hdf_spi", "group_hdf_uart",
    "group_hdf_pwm", "group_hdf_adc", "group_hdf_flash",
    "group_hdf_sensor", "group_hdf_led", "group_hdf_display", "group_hdf_audio",
)

# 驱动子系统里「写器件驱动」会用到的函数：函数级白名单（其余为框架内部 / 装配 / 单测）
DRIVER_FUNC_ALLOW = {
    "hdf_types.h": {"hdf_device_put", "hdf_service_check"},
    "hdf_system_if.h": {"hdf_device_get_role"},
    "driver_framework.h": {
        "hdf_driver_register",
        "hdf_irq_register", "hdf_irq_unregister", "hdf_irq_enable",
        "hdf_irq_disable", "hdf_irq_clear",
        "hdf_udelay", "hdf_mdelay",
    },
}
# 驱动侧要展开的结构体（入口 + 设备描述 + 设备对象；Host/注册表内部结构不展开）
DRIVER_STRUCT_ALLOW = {"hdf_driver_entry_t", "hdf_device_desc_t", "hdf_device"}
# 设备对象只列驱动会用到的字段（ref_count/state/host/published 属框架内部）
HDF_DEVICE_FIELDS = {"desc", "service_ops", "service_type", "service_abi", "priv", "caps"}

# 驱动常用宏：错误码 / 服务类型 / ABI / 能力位 / 初始化档位 / 中断触发 / 日志
_MACRO_PREFIXES = (
    "HDF_IFACE_", "HDF_ABI_", "HDF_OK", "HDF_E_", "HDF_INIT_", "HDF_PIN",
    "HDF_IRQ_TRIG_", "HDF_LOG_", "HDF_HDI_VERSION", "HDF_SERVICE_GET",
    "HDF_DRIVER_REGISTER",
)


def _want_macro(name: str) -> bool:
    return name.startswith(_MACRO_PREFIXES) or "_CAP_" in name


def _header_brief(path: pathlib.Path) -> str:
    raw = path.read_text(encoding="utf-8", errors="ignore")
    head = raw[:1200]
    m = re.search(r"@brief\s+(.+)", head)
    if m:
        s = m.group(1).strip().rstrip("*/ ").strip()
        s = re.sub(r"\s+", " ", s)
        if s:
            return s
    m = re.search(r"/\*\*?(.*?)\*/", head, re.S)
    if m:
        for ln in m.group(1).splitlines():
            s = ln.strip().lstrip("*").strip()
            if s and not s.startswith("@"):
                return s
    return "（头文件未写 @brief）"


def _req_text(req: dict) -> str:
    kind = req.get("kind")
    if kind == "always":
        return "常驻（裁剪不影响）"
    if kind == "subsystem":
        return f"需启用子系统集 `{req.get('name')}`"
    if kind == "component":
        return f"需启用组件 `{req.get('name')}`"
    if kind == "framework":
        return "需业务框架层（`app=demo`，`EOS_FRAMEWORK=1`）"
    return "—"


def _cell(s: str, n: int = 28) -> str:
    s = s.replace("|", "\\|").replace("\n", " ").strip()
    return s if len(s) <= n else s[: n - 1] + "…"


# ── HDI 契约结构体 / 宏解析 ──────────────────────────────────────

def _parse_members(body: str) -> list:
    """把结构体体逐条拆成函数指针成员（ops）与普通字段（cfg）。"""
    members, buf = [], []
    for raw_ln in body.splitlines():
        s = raw_ln.strip()
        if not s or s.startswith("/*") or s.startswith("*") or s.startswith("//"):
            continue
        trail = ""
        m = re.search(r"/\*(.*?)\*/\s*$", s)
        if m:
            trail = m.group(1).strip()
            s = s[: m.start()].rstrip()
        if not s:
            continue
        buf.append(s)
        if ";" not in s:
            continue
        sig = re.sub(r"\s+", " ", " ".join(buf)).rstrip(";").strip()
        buf = []
        fp = re.match(r".*?\(\s*\*\s*([A-Za-z_]\w*)\s*\)", sig)
        if fp:
            members.append({"kind": "fn", "name": fp.group(1), "sig": sig, "brief": trail})
        else:
            name = re.sub(r"\[[^\]]*\]", "", sig).split()[-1].lstrip("*")
            members.append({"kind": "field", "name": name, "sig": sig, "brief": trail})
    return members


_STRUCT_TYPEDEF_RE = re.compile(
    r"typedef\s+struct(?:\s+\w+)?\s*\{([\s\S]*?)\}\s*([A-Za-z_]\w*)\s*;")
_STRUCT_PLAIN_RE = re.compile(r"(?m)^struct\s+([A-Za-z_]\w*)\s*\{([\s\S]*?)\n\}\s*;")


def _struct_brief(doc_brief: str) -> str:
    b = (doc_brief or "").strip()
    if not b or b.startswith("="):
        return ""
    return b


def parse_structs(path: pathlib.Path) -> list:
    raw = path.read_text(encoding="utf-8", errors="ignore")
    out = []
    for m in _STRUCT_TYPEDEF_RE.finditer(raw):
        doc = ai._clean_doc(ai._preceding_block(raw, m.start()))
        members = _parse_members(m.group(1))
        out.append({
            "name": m.group(2), "brief": _struct_brief(doc["brief"]), "members": members,
            "kind": "contract" if any(x["kind"] == "fn" for x in members) else "cfg",
            "plain": False,
        })
    for m in _STRUCT_PLAIN_RE.finditer(raw):
        doc = ai._clean_doc(ai._preceding_block(raw, m.start()))
        members = _parse_members(m.group(2))
        out.append({
            "name": m.group(1), "brief": _struct_brief(doc["brief"]), "members": members,
            "kind": "contract" if any(x["kind"] == "fn" for x in members) else "cfg",
            "plain": True,
        })
    return out


_MACRO_RE = re.compile(
    r"(?m)^#define\s+(HDF_[A-Z0-9_]+)(\([^)]*\))?[ \t]+((?:[^\n]*\\\n)*[^\n]*)")


def parse_macros(path: pathlib.Path) -> list:
    raw = path.read_text(encoding="utf-8", errors="ignore")
    out = []
    for m in _MACRO_RE.finditer(raw):
        name, params, val = m.group(1), m.group(2) or "", m.group(3)
        if not _want_macro(name):
            continue
        val = re.sub(r"\\\n", " ", val)
        comment = ""
        cm = re.search(r"/\*(.*?)\*/\s*$", val)
        if cm:
            comment = cm.group(1).strip()
            val = val[: cm.start()].rstrip()
        val = re.sub(r"\s+", " ", val).rstrip("\\").strip()
        if not val:
            continue
        out.append({"name": name + params, "value": val, "brief": comment})
    return out


# ── 渲染 ─────────────────────────────────────────────────────────

def _render_struct(s: dict) -> list:
    members = s["members"]
    if s["name"] == "hdf_device":
        members = [mb for mb in members if mb["name"] in HDF_DEVICE_FIELDS]
    out = [f"**`{s['name']}`**" + (f" —— {s['brief']}" if s["brief"] else ""), ""]
    out.append("```c")
    if s.get("plain"):
        out.append(f"struct {s['name']} {{")
    else:
        out.append("typedef struct {")
    for mb in members:
        out.append(f"    {mb['sig']};")
    out.append("};" if s.get("plain") else f"}} {s['name']};")
    out.append("```")
    out.append("")
    for mb in members:
        if mb["brief"]:
            out.append(f"- `{mb['name']}`：{mb['brief']}")
    if any(mb["brief"] for mb in members):
        out.append("")
    return out


def _render_func(add, f: dict) -> None:
    add("```c")
    add(f["signature"])
    add("```")
    brief = (f.get("brief") or "").strip() or "（头文件注释未写）"
    add(f"- 说明：{brief}")
    tags = []
    if f.get("pre"):
        tags.append(f"@pre {f['pre']}")
    if f.get("post"):
        tags.append(f"@post {f['post']}")
    if f.get("isr"):
        tags.append(f"@isr {f['isr']}")
    if f.get("since"):
        tags.append(f"@since {f['since']}")
    if tags:
        add("- " + " · ".join(tags))
    add("")


def _render_macros(add, macros: list) -> None:
    if not macros:
        return
    add("宏：")
    add("")
    for m in macros:
        add(f"- `{m['name']}` = `{m['value']}`" + (f" —— {m['brief']}" if m["brief"] else ""))
    add("")


def render() -> str:
    ver = verlib.read_version()

    all_headers = list(ai.iter_public_headers())
    total_h = len(all_headers)
    total_f = sum(len(ai.parse_header(p)) for p, _rel, _g in all_headers)

    # ── 上层 ──
    upper: dict[str, list] = {}
    for path, rel, grp in all_headers:
        if grp in UPPER_GROUPS:
            upper.setdefault(grp, []).append({
                "rel": rel, "brief": _header_brief(path), "funcs": ai.parse_header(path),
            })
    up_order = [g for g in ai.GROUP_DEFS if g in upper] + [g for g in sorted(upper) if g not in ai.GROUP_DEFS]
    up_h = sum(len(v) for v in upper.values())
    up_f = sum(len(h["funcs"]) for v in upper.values() for h in v)

    # ── 驱动：HDI 契约 + 驱动入口白名单 ──
    driver_hdi = []
    for path, rel, grp in all_headers:
        if grp in DRIVER_HDI_GROUPS:
            driver_hdi.append({
                "rel": rel, "grp": grp, "brief": _header_brief(path),
                "structs": parse_structs(path), "macros": parse_macros(path),
                "funcs": [f for f in ai.parse_header(path)
                          if f["name"] in DRIVER_FUNC_ALLOW.get(path.name, set())],
            })
    fw_path = ROOT / "driver" / "framework" / "include" / "driver_framework.h"
    fw_structs = [s for s in parse_structs(fw_path) if s["name"] in DRIVER_STRUCT_ALLOW]
    fw_macros = parse_macros(fw_path)
    fw_funcs = [f for f in ai.parse_header(fw_path)
                if f["name"] in DRIVER_FUNC_ALLOW.get(fw_path.name, set())]

    drv_h = len(driver_hdi) + 1
    drv_f = sum(len(h["funcs"]) for h in driver_hdi) + len(fw_funcs)
    drv_s = sum(len(h["structs"]) for h in driver_hdi) + len(fw_structs)
    scope_h, scope_f, scope_g = up_h + drv_h, up_f + drv_f, len(up_order) + 1

    lines: list[str] = []
    add = lines.append
    add(f"# {OUT.stem}（开发者 API 参考 · V{ver}）")
    add("")
    add("> **文档信息**")
    add("> - 类型：开发指南")
    add("> - 状态：现行")
    add(f"> - 适用版本：V{ver}")
    add("> - 最后核对：2026-12-18")
    add("")
    add("> 本文件由 `tools/gen_api_doc.py` 从公共头**自动生成**（请勿手改；改完头文件注释后重跑 `--write`）。")
    add(f"> **对外范围：{scope_h} 个头 / {scope_f} 个函数 / {scope_g} 组 / {drv_s} 个契约结构体**："
        "① 上层业务 API（业务框架 + Foundation + 组件）；② 驱动子系统 API（HDI 服务契约 + 器件驱动入口）。")
    add(f"> 内核内部（KAL / 内核支撑件）与驱动框架内部项（Host / 注册表 / 装配 / PAL / 驱动侧 OSAL）**不在本文档**；"
        f"完整公共头集合仍为 {total_h} 头 / {total_f} 函数 / 26 组（全量见 `07-接口冻结清单.md`、`tools/api_frozen.txt`）。")
    add("> 裁剪后“当前配置还能用哪些 API”用 `./tools/eos api <关键字>` 查（按 `config/project.yaml` 闭包标可用/未启用代价）。")
    add("")
    add("## 0. 怎么查")
    add("")
    add("| 方式 | 用法 | 适合 |")
    add("|---|---|---|")
    add("| 本文件（离线） | §1 上层 API → §2 驱动 API；按分组 / 头文件找到函数 → 签名 + 说明 + 前置 / 后置 / ISR 标注 | 阅读、评审、随包查阅 |")
    add("| `tools/eos api` | `./tools/eos api fnd_config`（只列当前裁剪配置可用项，未启用标代价） | 裁剪后确认能不能用 |")
    add("| Doxygen HTML | `bash tools/check_all.sh` 第 6 步 → `build/doxygen/html/index.html` | 带跳转的浏览器阅读 |")
    add("")
    add("**只写两样东西**：业务逻辑（Application / Component）+ 设备驱动（Device Driver）；"
        "内核、总线控制器、调度、服务发现都由框架提供。")
    add("")
    add("| 你要写 | 用哪类 API | 看哪一节 | 入口 |")
    add("|---|---|---|---|")
    add("| 业务逻辑（`apps/<名>/`、组件） | 上层业务 API | §1 | `#include \"eos.h\"`（聚合版本 / 错误码 / 启动 / 生命周期 / samgr / framework） |")
    add("| 设备驱动（`driver/peripheral/<器件>.c`） | 驱动子系统 API | §2 | `#include \"driver_framework.h\"`（含全部 HDI 服务契约） |")
    add("")
    add("**边界（R3）**：业务层**不得** include `kernel/`、`driver/`；驱动层只依赖 HDI 服务契约（`*_ops_t`），"
        "不碰控制器寄存器。移植新 MCU（实现 `*_ll_ops_t`）不在本文档范围，见 `02-移植指南.md`。")
    add("")
    add("## 1. 上层业务 API（应用 / 组件开发）")
    add("")
    add("**写法 5 步**（样板见 `apps/demo`）：")
    add("")
    add("| 步 | 动作 | API |")
    add("|---|---|---|")
    add("| 1 | 启动入口 | `fnd_lifecycle_register(...)` 注册阶段 → `fnd_lifecycle_run_all()` → `fnd_boot_scheduler()` |")
    add("| 2 | 业务单元 | `fnd_ability_t { on_create; on_destroy; }`，按角色 `fnd_app_get(NULL, \"led.status\")` 取依赖 |")
    add("| 3 | 事件 / 定时 | `fnd_event_subscribe` / `fnd_event_publish` / `fnd_timer_create` |")
    add("| 4 | 配置 / 日志 / 存储 | `fnd_config_*` / `log.h` / `kv_*` |")
    add("| 5 | 裁剪 | `config/project.yaml`（`subsystems:` + `members:` + `components:`） |")
    add("")
    add("> 版本 / 错误码 / 启动 / 生命周期 / 服务管理（samgr）/ framework 的公共头都在 `group_fnd_core` 内（`eos.h` 已聚合）。")
    add("> 各组“可用条件”说明裁剪到哪些子系统 / 组件后可见。")
    add("")
    add("### 1.1 分组总览")
    add("")
    add("| 分组 | 说明 | 可用条件 | 头文件 | 函数 |")
    add("|---|---|---|---:|---:|")
    for g in up_order:
        title, req, _ = ai.GROUP_DEFS.get(g, (g, {}, None))
        hs = upper[g]
        nf = sum(len(h["funcs"]) for h in hs)
        add(f"| [`{g}`](#{g.lower()}) | {_cell(title, 40)} | {_req_text(req)} | {len(hs)} | {nf} |")
    add("")
    add("### 1.2 分组详细参考")
    add("")
    for g in up_order:
        title, req, note = ai.GROUP_DEFS.get(g, (g, {}, None))
        add(f"### {g}")
        add("")
        add(f"**{title}** · 可用条件：{_req_text(req)}" + (f" · {note}" if note else ""))
        add("")
        for h in upper[g]:
            add(f"#### `{h['rel']}`")
            add("")
            add(f"{h['brief']}")
            add("")
            if not h["funcs"]:
                add("- （本头仅类型 / 宏 / 常量声明，无函数原型）")
                add("")
                continue
            for f in h["funcs"]:
                _render_func(add, f)
            add("")
    add("## 2. 驱动子系统 API（设备驱动开发）")
    add("")
    add("走同一条路：**自己的 `*_cfg_t` → 自己的 `*_ops_t` → `hdf_driver_entry_t`（bind / init / release）→"
        " 在 bind 里按角色拿总线服务（`HDF_SERVICE_GET`）→ 调 `*_ops_t` 操作硬件**。")
    add("")
    add("| 步 | 要做的事 | 看哪节 |")
    add("|---|---|---|")
    add("| 1 | 定配置结构体（如 `led_cfg_t { gpio_role; active_low; }`），与板 YAML `cfg:` 对应 | §2.1 |")
    add("| 2 | 写对外的 `*_ops_t`（如 `led_ops_t { on; off; toggle; is_on; }`） | §2.1 |")
    add("| 3 | 声明入口 `hdf_driver_entry_t { name; bind; init; release; }`，导出 `hdf_driver_<名>`；"
        "单测 / host 用 `hdf_driver_register(&entry)`，ARM 可用 `HDF_DRIVER_REGISTER(var, entry)` | §2.2 |")
    add("| 4 | `bind`：读 `dev->desc->config`；`hdf_device_get_role(\"led.run\")` 取依赖设备；"
        "`HDF_SERVICE_GET(dev, HDF_IFACE_GPIO, HDF_ABI_GPIO, HDF_ABI_GPIO, gpio_ops_t)` 取总线 ops；"
        "挂 `dev->service_ops / service_type / service_abi` | §2.2 / §2.1 |")
    add("| 5 | `init`：探测 / 建链；时序用 `hdf_udelay`（<1 ms 忙等）/ `hdf_mdelay`（≥1 ms 可调度）；失败返回 `HDF_E_*` | §2.3 |")
    add("| 6 | `release`：`hdf_device_put` 归还依赖设备引用，清 `priv` | §2.2 |")
    add("| 7 | 上层取用：按角色拿设备 → `HDF_SERVICE_GET` 取 `*_ops_t`（NULL 必须判） | §2.1 |")
    add("| 8 | 可选：中断 `hdf_irq_register / unregister / enable / disable / clear`（ISR 内禁止阻塞） | §2.2 |")
    add("| 9 | 板上接通：板 YAML 加 `devices:` 项 → `python3 tools/gen_board.py --board <板>` 生成设备表 | `02-移植指南`（芯片移植层在源码仓） |")
    add("")
    add("完整样板：`driver/peripheral/led.c`（LED 闪烁，不碰寄存器，只调 `gpio_ops_t`）与 `driver/peripheral/sensor/sht30.c`"
        "（I2C 器件，含 CRC 与转换等待）。")
    add("")
    add("### 2.1 HDI 服务契约（`*_ops_t` / `*_cfg_t` / 宏）")
    add("")
    add("每个外设类一组契约：`*_ops_t`（控制器 / 器件提供的能力）+ `*_cfg_t`（板 YAML 的 `cfg:` 段）+ 能力位宏。")
    add("")
    for h in driver_hdi:
        if h["grp"] == "group_hdf_core":
            continue                                   # 核心类型/取服务统一放 §2.3
        add(f"#### `{h['rel']}`")
        add("")
        add(f"{h['brief']}")
        add("")
        for f in h["funcs"]:
            _render_func(add, f)
        for s in h["structs"]:
            lines.extend(_render_struct(s))
        _render_macros(add, h["macros"])
    add("### 2.2 设备模型与驱动入口（`driver_framework.h`）")
    add("")
    add("> 本文件对外只展开器件驱动用得到的部分：驱动入口、设备描述、设备对象字段、中断与延时。"
        "Host 注册（`hdf_host_register`）、设备表注册（`hdf_device_register`）、装配（`hdf_devmgr_init`）"
        "由板表生成器与启动流程调用，不属驱动作者接口。")
    add("")
    for s in fw_structs:
        lines.extend(_render_struct(s))
    add("> 注册入口：host / 单测用 `hdf_driver_register(&entry)` 运行期登记（声明见 `driver_framework.h`）；"
        "ARM 静态段用宏 `HDF_DRIVER_REGISTER(var, entry)`。")
    add("")
    add("**函数**")
    add("")
    for f in fw_funcs:
        _render_func(add, f)
    _render_macros(add, fw_macros)
    add("### 2.3 取服务、延时、日志与句柄（`hdf_types.h` / `hdf_system_if.h`）")
    add("")
    for h in driver_hdi:
        if h["grp"] == "group_hdf_core":
            add(f"#### `{h['rel']}`")
            add("")
            add(f"{h['brief']}")
            add("")
            for f in h["funcs"]:
                _render_func(add, f)
            _render_macros(add, h["macros"])
    add("**`HDF_SERVICE_GET` 用法**：`HDF_SERVICE_GET(dev, HDF_IFACE_GPIO, HDF_ABI_GPIO, HDF_ABI_GPIO, gpio_ops_t)`"
        " —— 内部调 `hdf_service_check` 校验 `service_type` 与 ABI 区间，返回 `const struct_type *`；不匹配返回 NULL。")
    add("")
    add("**引用计数约定**：`hdf_device_get_role` 返回的句柄带引用，用完必须 `hdf_device_put(dev)`；"
        "驱动 `release()` 里对 `bind()` 拿到的依赖设备各 put 一次。")
    add("")
    add("**错误码**：成功 `HDF_OK`；失败返回负值 `HDF_E_*`（见 `hdf_types.h` 宏表）；不得自造错误码、不得返回裸 errno。")
    add("")
    add("**时序**：`hdf_udelay(us)` 仅用于 `<1 ms` 且 `<=1000 us` 的忙等；`>=1 ms` 用 `hdf_mdelay(ms)`（可调度）。")
    add("")
    add("---")
    add("")
    add("> 生成器：`tools/gen_api_doc.py`（门禁 `--check` 在 `tools/check_all.sh` 第 1 步与 `verify_v09.sh` H 段）。")
    add("> 修改 API 注释 / 签名后请执行 `python3 tools/gen_api_doc.py --write` 并随提交更新本文件。")
    add("> 本文件只含对外两类接口；完整 75 头 / 429 函数（含内部层）见 `07-接口冻结清单.md`。")
    add("")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="生成/校验公共 API 参考文档")
    ap.add_argument("--write", action="store_true", help="写入 docs/output/developer/08-API参考.md")
    ap.add_argument("--check", action="store_true", help="校验磁盘文档与生成结果一致")
    args = ap.parse_args(argv)

    text = render()
    if not text or "```c" not in text:
        print("[gen-api-doc] 未扫到公共头函数（路径错误？）", file=sys.stderr)
        return 2

    if args.write:
        OUT.parent.mkdir(parents=True, exist_ok=True)
        OUT.write_text(text, encoding="utf-8", newline="\n")
        print(f"[gen-api-doc] 已写 {OUT}（{len(text.splitlines())} 行）")
        return 0

    if args.check:
        if not OUT.is_file():
            print(f"[gen-api-doc] ✘ 缺 {OUT}（先 --write）", file=sys.stderr)
            return 1
        disk = OUT.read_text(encoding="utf-8").replace("\r\n", "\n")
        if disk != text:
            print("[gen-api-doc] ✘ API 参考已过期：跑 python3 tools/gen_api_doc.py --write 刷新",
                  file=sys.stderr)
            return 1
        print("[gen-api-doc] OK：API 参考与公共头一致")
        return 0

    print(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
