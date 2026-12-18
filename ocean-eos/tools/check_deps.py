#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_deps.py —— 分层依赖规则检查（V0.5：按两子系统重写）

规则来源：
  docs/architecture/00-架构总览.md §0.6（R1–R4）
  docs/output/standards/01-编码规范.md §5（禁则总表）
  docs/proposals/V0.5.0.0-内核层双子系统重构立项报告.md §7（工程门禁）

V0.5 改写的三处：
  1. 分层单元从「kernel/hdf + kernel/osal」变成「kernel/* + driver/*」两套
  2. OS 头的允许范围收窄：只有 kernel/rtos/**（各 RTOS 的 KAL 实现与 port）
     与 driver/adapter/osal/<后端>/ 可以 include RTOS 头
  3. 新增两条方向约束（提案 §4.3）：
       driver → kernel 只允许经 adapter/osal/kal/ 转发 KAL
       kernel/components 不得引用 driver/（内核扩展不得依赖驱动侧适配层）

检查内容：
  1. 越层 include
  2. 组件互 include
  3. 应用层禁则
  4. 头文件自足（用了 NULL 就必须自己 include 提供者）
  5. 方向约束（driver ↔ kernel、hdi ← framework）

用法：
  python3 tools/check_deps.py            # 全量检查
  python3 tools/check_deps.py --quiet    # 只输出结论

退出码：0 无违规；1 有违规。
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# ── OS 头文件黑名单（出现即违规，白名单目录除外）──
OS_HEADERS = [
    r"(^|/)freertos",          # FreeRTOS.h, FreeRTOSConfig.h, freertos/ 目录
    r"(^|/)task\.h$",
    r"(^|/)queue\.h$",
    r"(^|/)semphr\.h$",
    r"(^|/)timers\.h$",
    r"(^|/)event_groups\.h$",
    r"(^|/)stream_buffer\.h$",
    r"(^|/)portmacro\.h$",
    r"(^|/)zephyr/",
    r"(^|/)zephyr\.h$",
    r"(^|/)rtthread\.h$",
    r"(^|/)rtthread/",
    r"(^|/)tx_api\.h$",        # ThreadX
    r"(^|/)cmsis_os2?\.h$",
]

# ── 允许碰 OS 头的目录（白名单，按前缀）──
# kernel/rtos/ 是「RTOS 实现」本身；driver/adapter/osal/<后端>/ 是驱动侧原生适配。
# 除这两处之外任何地方出现 RTOS 头，都说明有人绕过了抽象层。
OS_HEADER_ALLOWED = (
    "kernel/rtos/",
    "driver/adapter/osal/",
)

# ── 两个都叫 components 的目录，必须分开写 ──
#   kernel/components/   内核子系统的内建件（diag / trace / cpup / backtrace）
#   components/          L4 组件层（communication / storage / utils / update）
#
# 这里曾经写成 `(^|/)components/`，那是错的：它会匹配**任何层级**的同名目录。
# 改名之后 kernel/kal 只要 include kernel/components/diag/include/diag.h 就会被判
# "越界依赖 L4 组件" —— 规则开始说谎，比没有规则更糟。一律用 `^` 锚顶层。
L4_COMP  = r"^components/"
KNL_COMP = r"^kernel/components/"

LAYER_RULES = {
    "kernel/kal":     OS_HEADERS + [r"(^|/)driver/", r"(^|/)foundation/",
                                    L4_COMP, KNL_COMP, r"(^|/)apps/"],
    "kernel/rtos":    [r"(^|/)driver/", r"(^|/)foundation/",
                       L4_COMP, KNL_COMP, r"(^|/)apps/"],
    "kernel/arch":    OS_HEADERS + [r"(^|/)driver/", r"(^|/)foundation/",
                                    L4_COMP, KNL_COMP, r"(^|/)apps/"],
    # 内建件之间可以互相引用（diag 用 trace 记事件是正常的），所以本层不禁 KNL_COMP
    "kernel/components": OS_HEADERS + [r"(^|/)driver/", r"(^|/)foundation/",
                                    L4_COMP, r"(^|/)apps/"],
    "kernel/utils":   OS_HEADERS + [r"(^|/)driver/", r"(^|/)foundation/",
                                    L4_COMP, KNL_COMP, r"(^|/)apps/"],
    "kernel/support": OS_HEADERS + [r"(^|/)driver/", r"(^|/)foundation/",
                                    L4_COMP, KNL_COMP, r"(^|/)apps/"],
    # driver → kernel 方向本就允许（§1.2），所以驱动可以用内核诊断件；只禁 L4 组件
    "driver":         OS_HEADERS + [r"(^|/)foundation/", L4_COMP, r"(^|/)apps/"],
    "foundation":     OS_HEADERS + [r"(^|/)apps/"],
    # V0.8（V8-2）L4：业务框架层只允许 framework/include、framework/src、
    # foundation/include 公共头与 KAL 公共契约（kernel/kal/include）；
    # 禁止 driver/、kernel/ 其余目录、components/、apps/ 与任何 OS 头。
    "framework":      OS_HEADERS + [r"(^|/)driver/", r"(^|/)foundation/src/",
                                    r"(^|/)components/", r"(^|/)apps/",
                                    r"(^|/)kernel/(?!kal/include/)"],
    "components":     OS_HEADERS + [r"(^|/)driver/framework/core/", r"(^|/)apps/"],
    "apps":           OS_HEADERS + [r"(^|/)driver/", r"(^|/)kernel/"],
}

INC_RE = re.compile(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]')
# 只在 L4 组件文件之间检查互引，且必须锚顶层 —— 内核侧的 kernel/components 不是"组件"
COMP_INC_RE = re.compile(r"^/components/(?:[^/]+/)?([A-Za-z0-9_]+)/(?:include|src)/")


def component_of(rel: str):
    """components/<子系统>/<组件>/... → 组件名；非组件文件返回 None。"""
    parts = rel.split("/")
    if len(parts) >= 4 and parts[0] == "components":
        return parts[2]
    if len(parts) == 3 and parts[0] == "components":
        return parts[1]
    return None


# ── apps/ 禁则（正则，逐行）──
APP_PATTERNS = [
    (re.compile(r"#\s*if(?:def|ndef)?\s+.*\bOS_[A-Z_]+\b"),
     "apps 出现 #ifdef OS_*（规则 R3）"),
    (re.compile(r"\bwhile\s*\(\s*1\s*\)"),
     "apps 出现 while(1) 轮询（应事件驱动，见 06 §6.7）"),
    (re.compile(r"\b(?:malloc|calloc|realloc|free)\s*\("),
     "apps 直接用堆（应用 osal_mpool 或组件内存接口）"),
    (re.compile(r'"/dev/'),
     "apps 硬编码设备路径（应用 role，见 04 §4.2.3）"),
]

COMP_PATTERNS = [
    (re.compile(r"\bosal_thread_create(?:_static)?\s*\("),
     "组件自建线程（应走 fnd_task_spawn，见 05 §5.1 C4）"),
]

SKIP_DIR_NAMES = {"build", "third_party", ".git", ".cache", "cmake-build-debug"}


def iter_sources(base: Path):
    if not base.exists():
        return
    for f in base.rglob("*"):
        if f.suffix not in (".c", ".h"):
            continue
        parts = f.relative_to(ROOT).parts
        if any(p in SKIP_DIR_NAMES for p in parts):
            continue
        yield f, f.relative_to(ROOT).as_posix()


def layer_of(rel: str):
    for key in LAYER_RULES:
        if rel.startswith(key + "/"):
            return key
    return None


def os_header_allowed(rel: str) -> bool:
    return any(rel.startswith(p) for p in OS_HEADER_ALLOWED)


def check_includes(rel: str, text: str, violations: list[str]) -> None:
    layer = layer_of(rel)
    if layer is None:
        return

    patterns = LAYER_RULES[layer]
    cur_comp = component_of(rel)
    os_ok = os_header_allowed(rel)

    for lineno, line in enumerate(text.splitlines(), 1):
        hm = INC_RE.match(line)
        if not hm:
            continue
        inc = hm.group(1).replace("\\", "/")

        # 关键：项目里全是裸文件名 include（靠 -I 找），规则写的是路径前缀
        # （如 "(^|/)driver/"），直接拿 inc 去匹配永远不中 —— 老版本因此
        # 「扫描 177 个文件无违规」，实际有十几处违反分层。
        # 先解析成真实路径再判；解析不到（系统头）就退回原名。
        target = _resolve_inc(inc) or inc

        for p in patterns:
            if os_ok and p in OS_HEADERS:
                continue          # 白名单目录里的 RTOS 头是有意的
            if re.search(p, target, re.IGNORECASE):
                violations.append(
                    f"{rel}:{lineno}: include \"{inc}\"  ← 违反 {layer} 层规则（模式 {p}）"
                )
                break

        if cur_comp:
            cm = COMP_INC_RE.search("/" + inc)
            if cm and cm.group(1) != cur_comp:
                violations.append(
                    f"{rel}:{lineno}: include \"{inc}\"  ← 组件 {cur_comp} 引用了组件 {cm.group(1)}（规则 R2）"
                )



# ── 系统服务层的「接口钉」（V0.7 还债）──
#
# 只允许引用契约目录，不允许引用下层任何实现目录。
# 为什么需要它：LAYER_RULES 只管"能不能引用下层"，不管"引用的是下层的哪一部分"。
# 于是 foundation 引 driver/framework/include/driver_framework.h 一路放行 ——
# 而那里装着 host 注册、设备树、policy，全是装配内部结构。
# V0.6 实测：foundation 只用到 3 个符号，却引了整个框架头；另有一处直接引
# kernel/components/backtrace.h。两条都属于"方向对、路径错"。
PINNED_LAYERS = {
    # 系统服务层：只认两个契约目录。
    # 同层自引（^foundation/）是放行的 —— "子系统之间不得互相 include"（D2）
    # 不在这里管：那条规则需要知道每个文件属于哪个子系统集，由 check_substems.py
    # 用 subsystems/*.json 的归属表来查。两处分工：这里管"跨层"，那里管"跨集"。
    "foundation": (
        r"^foundation/",
        r"^kernel/kal/include/",
        r"^driver/hdi/include/",
    ),
    # 组件层：自己的头、KAL、HDI；外加 SAMGR 这一个例外（组件要注册自己）。
    # 其余 fnd_* 一律不许 —— 需要服务就 samgr_get，不要 include 服务层的头。
    # fnd_service.h 已在 V0.7.1 从白名单移除：组件全部改用 samgr_sa_desc_t 之后，
    # 再留着这条等于给"新写的组件继续用旧总线"开口子。
    "components": (
        r"^components/",
        r"^kernel/kal/include/",
        r"^driver/hdi/include/",
        r"^foundation/include/samgr\.h$",          # 横向设施①：服务管理（注册/查找）
        r"^foundation/include/fnd_task\.h$",      # 横向设施②：任务创建的唯一入口
        r"^foundation/include/fnd_ext\.h$",       # 横向设施③：扩展点（依赖倒置）
        r"^foundation/include/fnd_err\.h$",       # 全局错误码约定，与"使用某个服务"无关
    ),
    # 业务框架层（V0.8 / V8-2）：只认框架自身与 foundation 公共头 + KAL 公共契约。
    # 任何 driver/、kernel/ 私有、components/ 私有头在 _hdr_index 里解析得到即违规。
    "framework": (
        r"^framework/include/",
        r"^framework/src/",
        r"^foundation/include/",
        r"^kernel/kal/include/",
    ),
}

_HDR_INDEX = None


def _hdr_index():
    global _HDR_INDEX
    if _HDR_INDEX is not None:
        return _HDR_INDEX
    idx: dict[str, list[str]] = {}
    for f in ROOT.rglob("*.h"):
        parts = f.relative_to(ROOT).parts
        if any(p in SKIP_DIR_NAMES for p in parts):
            continue
        idx.setdefault(f.name, []).append(f.relative_to(ROOT).as_posix())
    _HDR_INDEX = idx
    return idx


def _resolve_inc(inc: str) -> str | None:
    """把 include 名解析成项目内相对路径（裸名取第一个命中的 .h）。"""
    cands = _hdr_index().get(inc.split("/")[-1])
    return cands[0] if cands else None


def check_pinned(rel: str, text: str, violations: list[str]) -> None:
    layer = layer_of(rel)
    if layer not in PINNED_LAYERS:
        return
    allow = PINNED_LAYERS[layer]
    idx = _hdr_index()
    for lineno, line in enumerate(text.splitlines(), 1):
        hm = INC_RE.match(line)
        if not hm:
            continue
        inc = hm.group(1).replace("\\", "/")
        cands = idx.get(inc.split("/")[-1])
        if not cands:
            continue
        if any(re.match(p, c) for c in cands for p in allow):
            continue                       # 命中白名单
        # 任何不在白名单里的项目内路径都算越层（不限于 kernel/driver/foundation —
        # 之前只判前两个，导致 components 引 foundation 被漏掉）
        bad = [c for c in cands if not any(re.match(p, c) for p in allow)]
        if bad:
            violations.append(
                f"{rel}:{lineno}: include \"{inc}\" → 实际 {bad[0]}  ← "
                f"{layer} 只能引用 kernel/kal/include/ 与 driver/hdi/include/（V0.7 接口钉）"
            )


def check_direction(rel: str, text: str, violations: list[str]) -> None:
    """提案 §4.3 的两条方向约束（比 LAYER_RULES 更细，单列出来便于报错说人话）。

    1. kernel/components 不得引用 driver/ 的任何东西
    2. driver/ 里只有 adapter/osal/kal/ 可以 include KAL（kal*.h / osal.h）
    """
    for lineno, line in enumerate(text.splitlines(), 1):
        hm = INC_RE.match(line)
        if not hm:
            continue
        inc = hm.group(1).replace("\\", "/")

        if rel.startswith("kernel/components/") and inc.startswith("driver/"):
            violations.append(
                f"{rel}:{lineno}: include \"{inc}\"  ← 内核扩展依赖了驱动侧（方向禁止，§4.3）")
        # adapter/osal/ 是驱动侧唯一的 OS 适配边界：drv_osal.h 的 KAL 内联段与
        # kal 后端都必须能看见 kal.h。除此之外任何 driver/ 文件直连 KAL 都算越界。
        if rel.startswith("driver/") and not rel.startswith("driver/adapter/osal/"):
            if re.match(r"^(kal|osal)(_[a-z]+)?\.h$", inc) or inc.startswith("kernel/kal/"):
                violations.append(
                    f"{rel}:{lineno}: include \"{inc}\"  ← 驱动层直接依赖 KAL；应经 drv_osal.h（D-V5-3）")


def check_patterns(rel: str, text: str, patterns, violations: list[str]) -> None:
    for lineno, line in enumerate(text.splitlines(), 1):
        stripped = line.strip()
        if stripped.startswith(("//", "*", "/*")):
            continue
        for rx, msg in patterns:
            if rx.search(line):
                violations.append(f"{rel}:{lineno}: {msg}")


def check_self_contained(rel: str, text: str, violations: list[str]) -> None:
    """用了 NULL 就必须自己 include 提供者（stddef/stdio/string/stdlib）。"""
    if not re.search(r"\bNULL\b", text):
        return
    incs = set(re.findall(r'#\s*include\s*[<"]([^>"]+)[>"]', text))
    if incs & {"stddef.h", "stdio.h", "string.h", "stdlib.h"}:
        return
    violations.append(f"{rel}: 使用 NULL 但未自行 include <stddef.h>（禁止依赖传递包含）")


# apps 不得直接 include 的三个 foundation 内部头（V0.6 / 门禁17 / V6-9）。
# 应用要拿设备走 fnd_app.h（依赖注入），而不是直连设备管理/设备 IO/服务总线。
APP_FORBIDDEN_INCLUDES = {
    "fnd_devmgr.h": "应用直连设备管理器；应走 fnd_app_get（门禁17）",
    "fnd_devio.h":  "应用直连设备 IO 封装；应走 fnd_app.h（门禁17）",
    "fnd_service.h": "应用直连服务总线；应走 fnd_app.h（门禁17）",
}


def check_app_includes(rel: str, text: str, violations: list[str]) -> None:
    if not rel.startswith("apps/"):
        return
    for lineno, line in enumerate(text.splitlines(), 1):
        hm = INC_RE.match(line)
        if not hm:
            continue
        inc = hm.group(1).replace("\\", "/")
        base = inc.rsplit("/", 1)[-1]
        if base in APP_FORBIDDEN_INCLUDES:
            violations.append(
                f"{rel}:{lineno}: include \"{inc}\"  ← {APP_FORBIDDEN_INCLUDES[base]}")


def selftest() -> int:
    """L4 自检：注入一个 framework/src 下的越层 include，必须被拦下。"""
    probe = ROOT / "framework" / "src" / "__l4_inject_selftest.c"
    if not probe.parent.exists():
        print("[check_deps] selftest 跳过：framework/ 不存在")
        return 2
    cases = [
        ('#include "hdf_internal.h"\n', "越层引用 driver 私有头应被拦"),
        ('#include "driver_framework.h"\n', "越层引用 driver 公共头应被拦"),
        ('#include "kal.h"\n', "KAL 公共契约应放行"),
        ('#include "samgr.h"\n', "foundation 公共头应放行"),
    ]
    ok = True
    try:
        for src, desc in cases:
            probe.write_text(src, encoding="utf-8")
            v: list[str] = []
            rel = probe.relative_to(ROOT).as_posix()
            check_includes(rel, src, v)
            check_pinned(rel, src, v)
            should_fail = "应被拦" in desc
            got_fail = len(v) > 0
            good = (got_fail == should_fail)
            ok = ok and good
            print(f"  [{'PASS' if good else 'FAIL'}] {desc}（违规 {len(v)}）")
    finally:
        try:
            probe.unlink()
        except OSError:
            pass
    print(f"[check_deps] L4 自检 {'通过' if ok else '失败'}")
    return 0 if ok else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true", help="只输出结论")
    ap.add_argument("--selftest", action="store_true",
                    help="L4 注入自检：造一个越层 include 的临时文件，确认会被拦下")
    args = ap.parse_args()

    if args.selftest:
        return selftest()

    violations: list[str] = []
    scanned = 0

    for layer in LAYER_RULES:
        for f, rel in iter_sources(ROOT / layer):
            text = f.read_text(encoding="utf-8", errors="ignore")
            scanned += 1
            check_includes(rel, text, violations)
            check_direction(rel, text, violations)
            check_pinned(rel, text, violations)
            check_self_contained(rel, text, violations)
            check_app_includes(rel, text, violations)
            if layer == "apps":
                check_patterns(rel, text, APP_PATTERNS, violations)
            elif layer == "components":
                check_patterns(rel, text, COMP_PATTERNS, violations)

    if violations:
        for v in violations:
            print("VIOLATION " + v)
        print(f"\n[check_deps] 扫描 {scanned} 个文件，{len(violations)} 处违规")
        return 1

    if not args.quiet:
        print(f"[check_deps] 扫描 {scanned} 个文件，无违规")
    return 0


if __name__ == "__main__":
    sys.exit(main())
