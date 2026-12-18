# -*- coding: utf-8 -*-
"""
tui.py —— `tools/eos trim` 四页裁剪 TUI（V0.9 / V9-36；V0.9 增强反馈版）

定位（立项报告 §10.1）：
  系统外壳，不是新规则来源：底层直接调 eoslib.components / eoslib.subsystems /
  eoslib.board / eoslib.project 的校验函数，规则唯一真值不复制。

四页（V0.9 增强：成员级裁剪 + 内核配套组件 + 更整洁布局）：
  ① 目标     target / board / rtos / app 均可 ← → 切换；rtos 可选（与 target 联动）
  ② 组件     L4 可裁组件（闭包/冲突/能力位置灰）+ 内核配套组件说明（kernel/components）
  ③ 子系统   集 → 成员 两级树：集必选 core-base；成员可按需勾选，依赖不满足即时红字
  ④ 总览     源文件清单 + 体积预算（实测未知显示 ?）+ `/` 搜索 API + 保存

运行环境：仅 Ubuntu（Linux）终端 + Python3 标准库 curses。
Windows 目前不支持（还未完善）——启动时直接给提示并退出（非崩溃）。

按键：1-4/Tab 切页 · ↑↓/j k 移动 · ←→/Enter 切换 · 空格 勾选 · s 保存生成 · q 退出
"""

from __future__ import annotations

import json
import pathlib
import sys
import unicodedata

from . import ROOT
from . import api_index
from . import board as boardlib
from . import components as complib
from . import project as projlib
from . import subsystems as sublib

WINDOWS_UNSUPPORTED = (
    "[eos trim] TUI 仅支持 Ubuntu（Linux）终端 + Python3 curses。\n"
    "           Windows 端目前不支持（还未完善）；请在 Ubuntu VM 里运行：\n"
    "             cd ~/OCEAN_eOS/ocean-eos && ./tools/eos trim"
)

# rtos → 代表 target（← → 选 rtos 时联动）
RTOS_TARGET = {"posix": "native", "freertos": "freertos", "zephyr": "zephyr"}
RTOS_CHOICES = ["posix", "freertos", "zephyr"]

# 内核配套组件（kernel/components/，内核子系统常驻件；不属于 L4 可裁组件闭包）
KERNEL_COMPANIONS = [
    ("diag",      "故障现场 / panic 诊断：启动自检、寄存器/栈摘要"),
    ("trace",     "事件环追踪：定长环记录关键事件（可 grep 回放）"),
    ("cpup",      "CPU 占用统计：按任务累计周期计数"),
    ("backtrace", "返回地址链回溯：启动自检 [bt] 与故障现场"),
]


# ─────────────────────────── 显示辅助（中文宽度）───────────────────────────

def _cw(ch: str) -> int:
    if unicodedata.combining(ch):
        return 0
    return 2 if unicodedata.east_asian_width(ch) in "WF" else 1


def dwidth(s: str) -> int:
    return sum(_cw(c) for c in s)


def fit(s: str, width: int) -> str:
    if width <= 0:
        return ""
    if dwidth(s) <= width:
        return s
    out, acc = [], 0
    limit = width - 1
    for ch in s:
        w = _cw(ch)
        if acc + w > limit:
            break
        out.append(ch)
        acc += w
    return "".join(out) + "…"


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


def pad(s: str, width: int) -> str:
    """按显示宽度右侧补空格（保证列对齐）。"""
    w = dwidth(s)
    if w >= width:
        return fit(s, width)
    return s + " " * (width - w)


# ─────────────────────────── 数据计算 ───────────────────────────

class State:
    def __init__(self, proj: dict, path: pathlib.Path, existed: bool):
        self.proj = proj
        self.path = path
        self.existed = existed
        self.dirty = False
        self.page = 0
        self.cur = [0, 0, 0, 0]
        self.filter = ""
        self.api_kw = ""
        self.api_hits = None
        self.msg = ""
        self.msg_kind = "info"    # info | ok | err | warn
        self.colors = {}

    def refresh(self):
        self.sets, _ = sublib.load_sets()
        self.proj["members"] = sublib.normalize_members(self.proj.get("members") or None, self.sets)
        self.errs, self.warns = projlib.validate(self.proj)
        self.pkgs, _ = complib.load_bundles()
        self.closure = projlib.closure(self.proj)
        self.causes = projlib.closure_causes(self.proj)
        self.boards = boardlib.list_boards()
        self.apps = projlib.list_apps()
        self.comp_names = sorted(self.pkgs)
        if self.filter:
            f = self.filter.lower()
            self.visible_comps = [c for c in self.comp_names
                                  if f in c.lower()
                                  or f in str(self.pkgs[c].get("summary", "")).lower()]
        else:
            self.visible_comps = list(self.comp_names)

        # 子系统页：集 → 成员 两级扁平行
        self.sys_rows: list = []
        for s in sublib.ALL_SETS:
            if s not in self.sets:
                continue
            self.sys_rows.append(("set", s, None))
            for m in sublib.set_member_names(self.sets, s):
                self.sys_rows.append(("member", s, m))

        self.cur[0] = clamp(self.cur[0], 0, 3)
        self.cur[1] = clamp(self.cur[1], 0, max(0, len(self.visible_comps) - 1))
        self.cur[2] = clamp(self.cur[2], 0, max(0, len(self.sys_rows) - 1))

    def note(self, text: str, kind: str = "info"):
        self.msg, self.msg_kind = text, kind

    def short_errs(self) -> list:
        return self.errs

    def demo_requirements_missing(self) -> list:
        """app=demo 需要但当前没选的成员（用于页面提示）。"""
        if self.proj.get("app") != "demo":
            return []
        out = []
        mem = self.proj["members"]
        enabled = set(self.proj.get("subsystems") or [])
        for st, ms in (("runtime", ["runtime", "config", "event"]),
                       ("hardware", ["devmgr"])):
            if st not in enabled:
                continue
            for m in ms:
                if m not in mem.get(st, []):
                    out.append(f"{st}.{m}")
        return out


# ─────────────────────────── TUI ───────────────────────────

def run(proj_path: pathlib.Path | None = None) -> int:
    if not sys.platform.startswith("linux"):
        print(WINDOWS_UNSUPPORTED, file=sys.stderr)
        return 2
    try:
        import curses
    except ImportError:
        print(WINDOWS_UNSUPPORTED, file=sys.stderr)
        return 2
    if not sys.stdout.isatty() or not sys.stdin.isatty():
        print("[eos trim] 需要交互式终端（TTY）；请在 Ubuntu VM 的终端里直接运行。",
              file=sys.stderr)
        return 2

    proj, path, existed = projlib.ensure_project(proj_path)
    st = State(proj, path, existed)
    st.refresh()
    if not existed:
        st.note(f"未找到 {path.name}：已载入默认全量配置；按 s 保存生成。", "info")
    try:
        curses.wrapper(_main_loop, st, curses)
    except KeyboardInterrupt:
        return 130
    except curses.error as e:
        print(f"[eos trim] 终端初始化/绘制失败（curses：{e}）。"
              f"请在 Ubuntu 的 xterm/gnome-terminal 等正常 TTY 下运行。", file=sys.stderr)
        return 2
    return 0


def _main_loop(scr, st: State, curses):
    try:
        curses.curs_set(0)
    except curses.error:
        pass
    scr.keypad(True)
    if curses.has_colors():
        try:
            curses.start_color()
            curses.use_default_colors()
            curses.init_pair(1, curses.COLOR_RED, -1)
            curses.init_pair(2, curses.COLOR_GREEN, -1)
            curses.init_pair(3, curses.COLOR_YELLOW, -1)
            curses.init_pair(4, curses.COLOR_CYAN, -1)
            curses.init_pair(5, curses.COLOR_BLUE, -1)
            st.colors = {"red": curses.color_pair(1), "green": curses.color_pair(2),
                         "yellow": curses.color_pair(3), "cyan": curses.color_pair(4),
                         "blue": curses.color_pair(5)}
        except curses.error:
            st.colors = {}

    while True:
        st.refresh()
        _draw(scr, st, curses)
        ch = scr.getch()
        if ch == curses.KEY_RESIZE:
            continue
        if _handle_key(scr, st, ch, curses):
            break


def _a(st: State, name: str):
    import curses as _c
    if name == "bold":
        return _c.A_BOLD
    if name == "dim":
        return _c.A_DIM
    if name == "rev":
        return _c.A_REVERSE
    return st.colors.get(name, _c.A_NORMAL)


def _put(scr, y: int, x: int, text: str, attr=0, width: int | None = None):
    import curses as _c
    h, w = scr.getmaxyx()
    if y < 0 or y >= h or x < 0 or x >= w:
        return
    avail = w - x - 1 if width is None else min(width, w - x - 1)
    if avail <= 0:
        return
    try:
        scr.addstr(y, x, fit(text, avail), attr)
    except _c.error:
        pass


def _rule(scr, y: int, w: int, attr=0):
    _put(scr, y, 0, "─" * max(1, w - 1), attr or _a_rule())


def _a_rule():
    import curses as _c
    return _c.A_DIM


TABS = ["①目标", "②组件", "③子系统", "④总览"]


def _draw(scr, st: State, curses):
    h, w = scr.getmaxyx()
    scr.erase()
    # ── 顶栏：标题 + 页签 + 脏标记 ──
    tabs = "  ".join(f"[{t}]" if i == st.page else f" {t} " for i, t in enumerate(TABS))
    left = " OCEAN_eOS V0.9 · 裁剪 TUI"
    _put(scr, 0, 0, left, _a(st, "bold") | _a(st, "cyan"))
    tx = min(dwidth(left) + 3, max(0, w - dwidth(tabs) - 14))
    _put(scr, 0, tx, tabs, _a(st, "bold"))
    if st.dirty:
        _put(scr, 0, max(0, w - 10), "● 未保存", _a(st, "yellow") | _a(st, "bold"))
    _put(scr, 1, 0, "─" * max(1, w - 1), _a(st, "dim"))

    body_top = 2
    body_h = h - 4
    if st.page == 0:
        _draw_target(scr, st, body_top, body_h, w)
    elif st.page == 1:
        _draw_components(scr, st, body_top, body_h, w)
    elif st.page == 2:
        _draw_subsystems(scr, st, body_top, body_h, w)
    else:
        _draw_overview(scr, st, body_top, body_h, w)

    # ── 底栏：消息 + 上下文键位 ──
    if st.msg:
        attr = _a(st, {"ok": "green", "err": "red", "warn": "yellow"}.get(st.msg_kind, "cyan"))
        _put(scr, h - 2, 0, " " + st.msg, attr, w - 1)
    else:
        _put(scr, h - 2, 0, " 提示：规则来自 eoslib（与门禁/构建同源）；s 保存并生成", _a(st, "dim"))
    hints = {
        0: " ←→ 切换当前行 · 1-4 切页 · s 保存生成 · q 退出",
        1: " ↑↓ 移动 · 空格 勾选组件 · / 过滤 · 1-4 切页 · s 保存 · q 退出",
        2: " ↑↓ 移动（集/成员）· 空格 勾选 · 1-4 切页 · s 保存生成 · q 退出",
        3: " ↑↓ 滚动 · / 搜索 API · 1-4 切页 · s 保存生成 · q 退出",
    }[st.page]
    _put(scr, h - 1, 0, hints, _a(st, "dim"))
    scr.refresh()


def _section(scr, st: State, y: int, w: int, title: str):
    """小节标题：cyan 粗体 + 余下短横线。"""
    _put(scr, y, 1, title, _a(st, "cyan") | _a(st, "bold"), w - 2)


# ─────────────────────────── 页面 ①：目标 ───────────────────────────

def _draw_target(scr, st: State, top: int, height: int, w: int):
    p = st.proj
    _section(scr, st, top, w, "① 目标 · 构建目标 / 板级 / RTOS / 应用入口")
    y = top + 2
    try:
        bd = boardlib.load_board(p["board"])
        devs = len(bd.get("devices") or [])
        mcu = bd.get("mcu", "host")
    except Exception:  # noqa: BLE001
        devs, mcu = 0, "?"

    rows = [
        ("target", p["target"], "可选：" + " / ".join(projlib.TARGETS)),
        ("board",  p["board"],  f"board/targets/{p['board']}.yaml · mcu={mcu} · {devs} 设备"),
        ("rtos",   p["rtos"],   "← → 直接选 RTOS：" + " / ".join(RTOS_CHOICES) + "（联动 target）"),
        ("app",    p["app"],    "apps/" + p["app"] + "（demo 需 runtime+hardware 集及其成员）"),
    ]
    for i, (k, v, hint) in enumerate(rows):
        sel = (i == st.cur[0])
        _put(scr, y, 1, "▶" if sel else " ", _a(st, "bold") | _a(st, "cyan"))
        _put(scr, y, 3, pad(k, 8), _a(st, "bold") if sel else _a(st, "dim"))
        _put(scr, y, 12, pad(v, 18), (_a(st, "reverse") | _a(st, "bold")) if sel else _a(st, "cyan"))
        _put(scr, y, 31, hint, _a(st, "dim"), w - 32)
        y += 1

    y += 1
    _section(scr, st, y, w, "校验（实时：板卡 / target / rtos / 集与成员 / 组件闭包 / app）")
    y += 1
    if not st.errs:
        _put(scr, y, 3, "✔ 校验通过", _a(st, "green") | _a(st, "bold"), w - 4)
        y += 1
    for e in st.errs[:max(0, height - (y - top) - 3)]:
        _put(scr, y, 3, "✘ " + e, _a(st, "red"), w - 4)
        y += 1
    for wn in st.warns[:3]:
        if y >= top + height - 1:
            break
        _put(scr, y, 3, "⚠ " + wn, _a(st, "yellow"), w - 4)
        y += 1

    # 底部：板卡与 RTOS 能力摘要
    by = top + height - 2
    if by > y:
        btxt = " · ".join(st.boards) if st.boards else "（无 board/targets/*.yaml）"
        _put(scr, by, 1, f"候选板：{btxt}", _a(st, "dim"), w - 2)
        _put(scr, by + 1, 1,
             f"当前目标能力位：{complib.caps_target(p['target'])}（组件 OSAL 能力按此校验）",
             _a(st, "dim"), w - 2)


# ─────────────────────────── 页面 ②：组件 ───────────────────────────

def _draw_components(scr, st: State, top: int, height: int, w: int):
    p = st.proj
    sel = set((p.get("components") or {}).keys())
    caps = complib.OSAL_CAPS.get(complib.caps_target(p["target"]), set())
    _section(scr, st, top, w,
             f"② 组件 · L4 可裁组件（闭包 {len(st.closure)}/{len(st.comp_names)}）"
             + (f" · 过滤 '{st.filter}'" if st.filter else " · / 过滤"))
    y = top + 2

    # 表头
    _put(scr, y, 2, pad("勾选", 5), _a(st, "dim"))
    _put(scr, y, 7, pad("名称", 8), _a(st, "dim"))
    _put(scr, y, 15, pad("子系统", 15), _a(st, "dim"))
    _put(scr, y, 30, "说明 / 闭包归属 / 能力位", _a(st, "dim"))
    y += 1

    comp_h = max(3, height - 10)
    start = clamp(st.cur[1] - comp_h // 2, 0, max(0, len(st.visible_comps) - comp_h))
    for idx in range(start, min(len(st.visible_comps), start + comp_h)):
        name = st.visible_comps[idx]
        pkg = st.pkgs[name]
        checked = name in sel
        pulled = (not checked) and (name in st.closure)
        bad_caps = [c for c in (pkg.get("requires", {}).get("osal_caps") or []) if c not in caps]
        box = "[x]" if checked else ("[+]" if pulled else "[ ]")
        attr = 0
        note = ""
        if bad_caps:
            attr = _a(st, "dim")
            note = f"  ✘ 能力不匹配：{', '.join(bad_caps)}"
        elif pulled:
            attr = _a(st, "cyan")
            cause = st.causes.get(name, [])
            note = f"  ← 由 {', '.join(cause)} 带入"

        cursor = (idx == st.cur[1])
        _put(scr, y, 1, "▶" if cursor else " ", _a(st, "bold") | _a(st, "cyan"))
        a2 = attr | (_a(st, "bold") if cursor else 0)
        _put(scr, y, 2, pad(box, 5), a2 | (_a(st, "green") if checked else 0))
        _put(scr, y, 7, pad(name, 8), a2)
        _put(scr, y, 15, pad(str(pkg.get("subsystem", "")), 15), a2 | _a(st, "dim"))
        summary = str(pkg.get("summary", ""))
        _put(scr, y, 30, summary + note, a2, w - 31)
        y += 1
    if not st.visible_comps:
        _put(scr, y, 4, "（没有匹配的组件；按 / 清空过滤）", _a(st, "dim"))

    # 闭包 / 校验摘要
    fy = top + height - 7
    _put(scr, fy, 1, f"闭包（{len(st.closure)}）：{', '.join(sorted(st.closure)) or '（无）'}",
         _a(st, "cyan"), w - 2)
    if st.errs:
        _put(scr, fy + 1, 1, "✘ " + st.errs[0], _a(st, "red"), w - 2)
    else:
        _put(scr, fy + 1, 1, "✔ 组件闭包 / 能力位校验通过", _a(st, "green"), w - 2)

    # 内核配套组件说明（常驻，不随 L4 组件裁剪）
    ky = fy + 3
    _section(scr, st, ky, w,
             "内核配套组件 · kernel/components（属内核子系统 kernel，常驻不可裁，不属于上面 L4 组件闭包）")
    for i, (nm, desc) in enumerate(KERNEL_COMPANIONS[:2]):
        _put(scr, ky + 1 + i, 3, pad(nm, 11) + desc, _a(st, "dim"), w - 4)
    line = "  ".join(f"{nm} {desc.split('：')[0]}" for nm, desc in KERNEL_COMPANIONS[2:])
    _put(scr, ky + 3, 3, line, _a(st, "dim"), w - 4)
    _put(scr, ky + 4, 3,
         "说明：内核配套件随内核层一起编入（diag/trace/cpup/backtrace），V0.9 三性改进批次起提供开关；"
         "当前常驻。", _a(st, "dim"), w - 4)


# ─────────────────────────── 页面 ③：子系统与成员 ───────────────────────────

def _draw_subsystems(scr, st: State, top: int, height: int, w: int):
    _section(scr, st, top, w, "③ 子系统 · 集 → 成员 两级裁剪（core-base 不可裁；成员依赖不满足会红字提示）")
    y = top + 2
    _put(scr, y, 2, pad("勾选", 5), _a(st, "dim"))
    _put(scr, y, 7, pad("子系统集 / 成员", 22), _a(st, "dim"))
    _put(scr, y, 30, "阶段 / 成员数 / 预算 / 说明", _a(st, "dim"))
    y += 1

    enabled = set(st.proj.get("subsystems") or [])
    mem = st.proj["members"]
    list_h = max(3, height - 11)
    cur = st.cur[2]
    start = clamp(cur - list_h // 2, 0, max(0, len(st.sys_rows) - list_h))

    for idx in range(start, min(len(st.sys_rows), start + list_h)):
        kind, s, m = st.sys_rows[idx]
        d = st.sets.get(s) or {}
        on_set = s in enabled
        cursor = (idx == cur)
        _put(scr, y, 1, "▶" if cursor else " ", _a(st, "bold") | _a(st, "cyan"))
        if kind == "set":
            req = d.get("required") is True
            box = "[x]" if on_set else "[ ]"
            b = d.get("budget") or {}
            info = (f"stage={sublib.STAGE_NAMES.get(d.get('stage'), '?')} · "
                    f"{len(d.get('members', []))} 成员 · ~{b.get('flash_kb', '?')}KB F / "
                    f"~{b.get('ram_kb', '?')}KB R" + (" · 不可裁" if req else ""))
            a = (_a(st, "bold") if cursor else 0)
            if req:
                a |= _a(st, "yellow")
            elif not on_set:
                a |= _a(st, "dim")
            _put(scr, y, 2, pad(box, 5), a | (_a(st, "green") if on_set else 0))
            _put(scr, y, 7, fit(f"{s}  {d.get('label', '')}", 22), a)
            _put(scr, y, 30, info, a | _a(st, "dim"), w - 31)
        else:
            req_set = d.get("required") is True
            chosen = m in (mem.get(s) or [])
            mi = sublib.member_info(st.sets, s, m)
            has_src = bool(mi.get("src"))
            locked = req_set
            box = "[x]" if (on_set and chosen) else "[ ]"
            deps = sublib.MEMBER_DEPS.get(m, [])
            tag = []
            if locked:
                tag.append("不可裁")
            if not has_src:
                tag.append("随组件")
            if deps:
                tag.append("依赖 " + ",".join(deps))
            if m in (sublib.SET_REQUIRED_MEMBERS.get(s) or []):
                tag.append("集必需")
            a = (_a(st, "bold") if cursor else 0)
            if not on_set or not chosen:
                a |= _a(st, "dim")
            if locked:
                a |= _a(st, "yellow")
            _put(scr, y, 2, "  " + pad(box, 3), a | (_a(st, "green") if (on_set and chosen) else 0))
            _put(scr, y, 7, "  " + pad(f"{m}  {mi.get('label', '')}", 20), a)
            desc = str(mi.get("desc", ""))
            tail = ("  · " + "/".join(tag)) if tag else ""
            _put(scr, y, 30, desc + tail, _a(st, "dim") if not cursor else 0, w - 31)
        y += 1

    # 校验摘要
    fy = top + height - 6
    if st.errs:
        for i, e in enumerate(st.errs[:3]):
            _put(scr, fy + i, 1, "✘ " + e, _a(st, "red"), w - 2)
    else:
        _put(scr, fy, 1, "✔ 子系统集与成员校验通过（依赖满足）", _a(st, "green"), w - 2)
        demo_miss = st.demo_requirements_missing()
        if demo_miss:
            _put(scr, fy + 1, 1, "⚠ app=demo 尚缺成员：" + ", ".join(demo_miss),
                 _a(st, "yellow"), w - 2)
    _put(scr, fy + 3, 1,
         "空格：集行=启用/停用整集 · 成员行=勾选/取消该成员（core-base 成员与集必需成员保护）",
         _a(st, "dim"), w - 2)


# ─────────────────────────── 页面 ④：总览 ───────────────────────────

def _draw_overview(scr, st: State, top: int, height: int, w: int):
    p = st.proj
    _section(scr, st, top, w, "④ 总览 · 源文件清单 / 体积预算 / API 搜索")
    y = top + 2

    comp_files, comp_errs = [], []
    for n in sorted(st.closure):
        comp_files += [x.name for x in complib.expand_sources(n, st.pkgs[n], comp_errs)]
    _, by_set, _ = sublib.collect_files(st.sets, p["members"])
    sub_files = []
    for name in sublib.ALL_SETS:
        if name in (p.get("subsystems") or []):
            sub_files += by_set.get(name, [])

    _put(scr, y, 1, f"源文件 · 组件 {len(comp_files)} 个（闭包 {len(st.closure)}） · "
                     f"子系统 {len(sub_files)} 个 · 板级 2 个 · 应用 apps/{p['app']}",
         _a(st, "bold"), w - 2)
    y += 1
    _put(scr, y, 3, "组件：" + (", ".join(sorted(set(comp_files))[:7]) +
                     (" …" if len(set(comp_files)) > 7 else "") or "（无）"), _a(st, "dim"), w - 4)
    y += 1
    _put(scr, y, 3, "子系统：" + ", ".join(sub_files[:8]) + (" …" if len(sub_files) > 8 else ""),
         _a(st, "dim"), w - 4)
    y += 2

    f_b = r_b = 0.0
    for n in st.closure:
        b = st.pkgs[n].get("budget") or {}
        f_b += float(b.get("flash_kb") or 0)
        r_b += float(b.get("ram_kb") or 0)
    mem = p["members"]
    for name in sublib.ALL_SETS:
        if name not in (p.get("subsystems") or []):
            continue
        d = st.sets.get(name) or {}
        budget = d.get("budget") or {}
        n_all = len(d.get("members", [])) or 1
        for m in (mem.get(name) or []):
            mi = sublib.member_info(st.sets, name, m)
            # 集预算不在成员级细分；集内成员启用时按比例仅供参考 —— 声明值不编数，
            # 这里只把整集预算记一次，避免"裁成员后预算跟着缩放"的假数字
            break
        _ = n_all, budget
        fb = float(budget.get("flash_kb") or 0)
        rb = float(budget.get("ram_kb") or 0)
        chosen = len(mem.get(name) or [])
        if chosen:
            # 集预算只按"整体仍是声明值"记一次（成员级预算未登记前不缩放）
            f_b += fb
            r_b += rb
    if p["app"] == "demo":
        try:
            fb = json.loads((ROOT / "framework" / "bundle.json").read_text(encoding="utf-8"))
            b = fb.get("budget") or {}
            f_b += float(b.get("flash_kb") or 0)
            r_b += float(b.get("ram_kb") or 0)
        except Exception:  # noqa: BLE001
            pass
    _put(scr, y, 1, "体积预算（声明值，非实测）", _a(st, "cyan") | _a(st, "bold"))
    _put(scr, y, 28, f"FLASH ≈ {f_b:.1f} KB · RAM ≈ {r_b:.1f} KB", _a(st, "bold"), w - 29)
    y += 1
    bar_w = max(10, min(36, w - 34))
    filled = int(clamp(r_b / 96.0, 0, 1) * bar_w)
    _put(scr, y, 1, f"RAM 预算 / 96 KB 上限：[{'#' * filled}{'.' * (bar_w - filled)}] "
                     f"{r_b:.1f}/96 KB", _a(st, "cyan"), w - 2)
    _put(scr, y + 1, 1, "实测体积：?（未实测，不编数；由 size_budget.py / trim_matrix.sh 产出）",
         _a(st, "dim"), w - 2)
    y += 3

    _section(scr, st, y, w, "API 搜索（按当前裁剪闭包：只列可用；未启用标启用代价） · 按 / 输入关键字")
    y += 1
    if st.api_hits is not None:
        _put(scr, y, 1, f"关键字 '{st.api_kw}'：命中 {len(st.api_hits)} 条", _a(st, "bold"), w - 2)
        y += 1
        max_rows = max(1, top + height - y - 1)
        for hdr, fn in st.api_hits[:max_rows]:
            mark = "可用" if hdr["available"] else "未启用"
            attr = 0 if hdr["available"] else _a(st, "dim")
            _put(scr, y, 3, pad(f"[{mark}]", 8) + pad(fn["name"], 26) + hdr["group"] + "  " + hdr["file"],
                 attr, w - 4)
            y += 1
        if not st.api_hits:
            _put(scr, y, 4, "（无命中）", _a(st, "dim"))
    else:
        _put(scr, y, 1, "按 / 搜索 API（如 fnd_config / uart / log）", _a(st, "dim"), w - 2)
        _put(scr, y + 1, 1, "按 s 保存 config/project.yaml 并生成 build/gen/{components,subsystems}.cmake 等",
             _a(st, "dim"), w - 2)


# ─────────────────────────── 输入 ───────────────────────────

def _prompt(scr, st: State, label: str):
    import curses as _c
    h, w = scr.getmaxyx()
    buf = ""
    try:
        _c.curs_set(1)
    except _c.error:
        pass
    try:
        while True:
            _put(scr, h - 2, 0, " " * max(1, w - 2))
            _put(scr, h - 2, 0, f" {label}{buf}", _a(st, "cyan"), w - 2)
            scr.refresh()
            ch = scr.getch()
            if ch in (10, 13, getattr(_c, "KEY_ENTER", 343)):
                return buf
            if ch == 27:
                return None
            if ch in (curses_key_backspace(), 127, 8):
                buf = buf[:-1]
            elif 32 <= ch < 127:
                buf += chr(ch)
    finally:
        try:
            _c.curs_set(0)
        except _c.error:
            pass


def curses_key_backspace() -> int:
    import curses as _c
    return getattr(_c, "KEY_BACKSPACE", 263)


def _auto_board_for(st: State, target: str):
    """按 target 选一个兼容板（保留当前板若兼容）。"""
    def compat(t, mcu):
        if t in ("native", "freertos_posix"):
            return mcu == "host"
        if t == "esp32":
            return mcu.lower().startswith("esp")
        return mcu != "host" and not mcu.lower().startswith("esp")

    try:
        mcu = str(boardlib.load_board(st.proj["board"]).get("mcu", "host"))
    except Exception:  # noqa: BLE001
        mcu = "host"
    if compat(target, mcu) and st.proj["board"] in st.boards:
        return st.proj["board"]
    if target in ("native", "freertos_posix"):
        return "host"
    if target == "esp32":
        return next((b for b in st.boards if "esp32" in b), st.proj["board"])
    return next((b for b in st.boards if "stm32" in b), st.proj["board"])


def _handle_key(scr, st: State, ch: int, curses) -> bool:
    if ch in (ord("q"), ord("Q")):
        return True
    if ch in (ord("1"), ord("2"), ord("3"), ord("4")):
        st.page = ch - ord("1")
        return False
    if ch in (9, ord("l"), ord("h")):
        st.page = (st.page + (1 if ch != ord("h") else -1)) % 4
        return False
    if ch == ord("?"):
        st.note("1-4/Tab 切页 · ↑↓ 移动 · ←→ 切换 · 空格 勾选 · / 搜索 · s 保存 · q 退出", "info")
        return False
    if ch == curses.KEY_RESIZE:
        return False
    if ch in (curses.KEY_UP, ord("k")):
        st.cur[st.page] = max(0, st.cur[st.page] - 1)
        return False
    if ch in (curses.KEY_DOWN, ord("j")):
        st.cur[st.page] += 1
        st.refresh()
        return False
    if ch == ord("/"):
        if st.page == 1:
            v = _prompt(scr, st, "组件过滤（空=清除）：")
            if v is not None:
                st.filter = v.strip()
                st.cur[1] = 0
        elif st.page == 3:
            v = _prompt(scr, st, "API 关键字：")
            if v is not None:
                st.api_kw = v.strip()
                idx = api_index.build_index(st.proj)
                st.api_hits = api_index.search(idx, st.api_kw) if st.api_kw else []
                st.note(f"API 搜索完成：{len(st.api_hits)} 条命中（可用性按当前裁剪闭包）", "info")
        else:
            st.note("搜索在②组件（过滤）/④总览（API）页可用", "info")
        return False
    if ch in (curses.KEY_LEFT, curses.KEY_RIGHT, ord(" "), 10, 13, getattr(curses, "KEY_ENTER", 343)):
        _act(scr, st, ch, curses)
        return False
    if ch in (ord("s"), ord("S")):
        _save(scr, st, curses)
        return False
    return False


def _act(scr, st: State, ch: int, curses):
    p = st.proj
    step = -1 if ch == curses.KEY_LEFT else 1

    if st.page == 0:
        row = st.cur[0]
        if row == 0:
            i = projlib.TARGETS.index(p["target"]) if p["target"] in projlib.TARGETS else 0
            p["target"] = projlib.TARGETS[(i + step) % len(projlib.TARGETS)]
            p["rtos"] = projlib.TARGET_RTOS[p["target"]]
            p["board"] = _auto_board_for(st, p["target"])
            st.dirty = True
        elif row == 1:
            if st.boards:
                i = st.boards.index(p["board"]) if p["board"] in st.boards else 0
                p["board"] = st.boards[(i + step) % len(st.boards)]
                st.dirty = True
        elif row == 2:
            # rtos 直接可选：posix / freertos / zephyr（联动 target 与板）
            cur = p["rtos"] if p["rtos"] in RTOS_CHOICES else "posix"
            i = RTOS_CHOICES.index(cur)
            p["rtos"] = RTOS_CHOICES[(i + step) % len(RTOS_CHOICES)]
            p["target"] = RTOS_TARGET[p["rtos"]]
            p["board"] = _auto_board_for(st, p["target"])
            st.dirty = True
            st.note(f"rtos={p['rtos']} → target={p['target']} / board={p['board']}"
                    f"（可再在 target/board 行细调）", "info")
        elif row == 3:
            if st.apps:
                i = st.apps.index(p["app"]) if p["app"] in st.apps else 0
                p["app"] = st.apps[(i + step) % len(st.apps)]
                st.dirty = True
        return

    if st.page == 1:
        if ch not in (ord(" "), 10, 13, getattr(curses, "KEY_ENTER", 343)):
            return
        if not st.visible_comps:
            return
        name = st.visible_comps[clamp(st.cur[1], 0, len(st.visible_comps) - 1)]
        comps = p.setdefault("components", {})
        if name in comps:
            del comps[name]
        elif name in st.closure:
            cause = st.causes.get(name, [])
            st.note(f"{name} 被 {', '.join(cause) or '依赖'} 带入，不能单独去掉（先去掉上游根组件）", "err")
            return
        else:
            comps[name] = {}
        st.dirty = True
        return

    if st.page == 2:
        if ch not in (ord(" "), 10, 13, getattr(curses, "KEY_ENTER", 343)):
            return
        idx = st.cur[2]
        if idx >= len(st.sys_rows):
            return
        kind, s, m = st.sys_rows[idx]
        d = st.sets.get(s) or {}
        req_set = d.get("required") is True
        if kind == "set":
            subs = list(p.get("subsystems") or [])
            if req_set:
                st.note(f"{s} 是 required=true（核心底座不可裁），不能取消", "err")
                return
            if s in subs:
                subs.remove(s)
            else:
                subs.append(s)
            p["subsystems"] = [x for x in sublib.ALL_SETS if x in subs]
        else:
            enabled = s in (p.get("subsystems") or [])
            if not enabled:
                st.note(f"{s} 集未启用：先在集行按空格启用", "err")
                return
            if req_set:
                st.note(f"{s} 是 required 集：其成员不可裁", "err")
                return
            lst = list(st.proj["members"].get(s) or [])
            if m in lst:
                lst.remove(m)
            else:
                lst.append(m)
            # 保持 JSON 顺序
            order = sublib.set_member_names(st.sets, s)
            p["members"][s] = [x for x in order if x in lst]
        st.dirty = True
        return


def _save(scr, st: State, curses):
    errs, _ = projlib.validate(st.proj)
    if errs:
        st.note(f"校验未通过，拒绝保存：{errs[0]}（共 {len(errs)} 项）", "err")
        return
    try:
        path = projlib.save_project(st.proj, st.path)
        files = projlib.generate(st.proj, conf_path=st.path)
        idx = api_index.build_index(st.proj, _rel(st.path))
        api_index.write_index(idx)
        st.existed, st.dirty = True, False
        st.note(f"已保存 {path.name} 并生成 {len(files) + 1} 个产物"
                f"（build/gen/{{components,subsystems}}.cmake + config_*.h + api_index.json + board/gen）",
                "ok")
    except SystemExit as e:
        st.note(f"生成失败：{e}", "err")
    except Exception as e:  # noqa: BLE001
        st.note(f"保存/生成失败：{type(e).__name__}: {e}", "err")


def _rel(p: pathlib.Path) -> str:
    try:
        return pathlib.Path(p).resolve().relative_to(ROOT).as_posix()
    except ValueError:
        return str(p)
