#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_samgr_deps.py —— SAMGR 依赖图的编译期校验（补 §12「deps 环只有运行期兜底」）

为什么要有这个脚本
------------------
`samgr.c` 的 `start_with_deps()` 只用 `depth > 8` 兜住依赖环。那意味着：

  * 环在**运行期**才暴露，表现形式是"启动到第 8 层就 FAULT"，日志里看不出是谁依赖谁；
  * 配置写错（stage 排反、ID 拼错）同样只在运行期炸，而且报的是 E_INVAL，
    看起来像"服务不存在"，实际是"ID 写错了"。

这两类错误都是纯静态的，能在编译期查出来，就不该留到板上。

查四件事
--------
1. **ID 表自洽**：`samgr_ids.h` 里的 `SA_ID_*` 值必须唯一，且落在自己声明的段内
   （0x00xx 核心 / 0x01xx 运行 / 0x02xx 硬件 / 0x03xx 增强）。
2. **deps 引用已定义**：`.deps` 里出现的 ID 必须在 `samgr_ids.h` 里存在。
   拼错一个字母，运行期就是 E_INVAL，而编译期毫无提示。
3. **无环**：DFS 三色染色，环上的节点全部打印出来（不是只报"有环"）。
4. **stage 单调**：被依赖者的 stage 必须 ≤ 依赖者的 stage。否则"我到阶段 N 才起，
   却依赖一个阶段 N+1 才起的服务"，`run_stage` 走完也起不来，服务永久 REGISTERED。

支持哪些写法
------------
`deps` 只解析**内联初始化列表**这一种：

    .deps = (const samgr_id_t[]){ SA_ID_IPC, SA_ID_KV, 0 }

用静态数组（`.deps = g_xxx_deps`）时请把数组定义也写成内联形式，或在
`ARRAY_DEPS` 白名单里登记 —— 故意不猜：猜错的解析器比没有解析器更糟。

用法
----
    python3 tools/check_samgr_deps.py            # 正常检查
    python3 tools/check_samgr_deps.py --verbose  # 打印解析到的图

退出码：0 通过；1 有错；2 找不到文件（说明调用路径错了，不是配置错）。
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IDS_H = os.path.join(ROOT, "foundation", "include", "samgr_ids.h")

# 扫描范围：注册点可能在 foundation（基础服务）与 components（组件）
SCAN_DIRS = [
    os.path.join(ROOT, "foundation", "src"),
    os.path.join(ROOT, "components"),
]

STAGE_ORDER = {"EARLY": 0, "SERVICE": 1, "DEVICE": 2, "READY": 3}

# 段名 → (下界, 上界宏名)，用于段位校验
SEGMENTS = [
    ("核心", 0x0001, "SA_ID_SEG_CORE_HI"),
    ("运行", 0x0100, "SA_ID_SEG_RUN_HI"),
    ("硬件", 0x0200, "SA_ID_SEG_HW_HI"),
    ("增强", 0x0300, "SA_ID_SEG_EXT_HI"),
]

# 故意不解析的数组式 deps：出现就提示，而不是静默漏掉
ARRAY_DEPS = {}


def die(msg):
    print(f"[deps] ✘ {msg}", file=sys.stderr)
    return 2


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def parse_ids(text):
    """返回 {名字: 值}；顺带解析出各段上界。"""
    ids = {}
    for m in re.finditer(r"^\s*#define\s+(SA_ID_\w+)\s+(0x[0-9A-Fa-f]+|\d+)\b",
                         text, re.M):
        name, val = m.group(1), int(m.group(2), 0)
        if name.endswith("_HI"):
            ids[name] = val
        else:
            ids[name] = val
    return ids


def check_ids(ids, problems):
    seen = {}
    for name, val in ids.items():
        if name.endswith("_HI"):
            continue
        if val in seen:
            problems.append(f"ID 撞号：{name} 与 {seen[val]} 都是 0x{val:04X}")
        else:
            seen[val] = name

        # 段位：值必须落在 [下界, 上界] 之内
        lo, hi_name = 0, None
        for _seg, seg_lo, seg_hi in SEGMENTS:
            if val >= seg_lo:
                lo, hi_name = seg_lo, seg_hi
        hi = ids.get(hi_name, 0)
        if not (lo <= val <= hi):
            problems.append(f"段位越界：{name}=0x{val:04X} 不在 "
                            f"0x{lo:04X}..0x{hi:04X}（{hi_name}）内")
    return seen


def iter_sources():
    for d in SCAN_DIRS:
        if not os.path.isdir(d):
            continue
        for base, _dirs, files in os.walk(d):
            for fn in files:
                if fn.endswith(".c"):
                    yield os.path.join(base, fn)


# 注册点：找 .id = SA_ID_X，然后在同一段文本里找 .stage
RE_ID = re.compile(r"\.id\s*=\s*(SA_ID_\w+)")
RE_STAGE = re.compile(r"\.stage\s*=\s*\(?\s*uint8_t\s*\)?\s*SAMGR_STAGE_(\w+)")
RE_DEPS = re.compile(r"\.deps\s*=\s*\(\s*const\s+samgr_id_t\s*\[\s*\]\s*\)\s*\{([^}]*)\}", re.S)
RE_DEPS_ARRAY = re.compile(r"\.deps\s*=\s*([A-Za-z_]\w*)")


def parse_services():
    """返回 {id名: {"stage": str|None, "deps": [id名], "file": path}}"""
    svcs = {}
    for path in iter_sources():
        text = read(path)
        matches = list(RE_ID.finditer(text))
        for i, m in enumerate(matches):
            idname = m.group(1)

            # 扫描窗口**必须止于下一个注册点**，不能只看固定长度：
            # svc_reg.c 一个文件里有 6 个服务块，每块约 200 字符。用固定 600 的
            # 窗口时，第一个服务的窗口会盖住第三、四个块 —— 那个块里的 .deps
            # 就会被记到第一个服务头上，图上凭空多出一条边。
            # 这种错误不会报错、只会让"环"和"stage 倒置"指向错的对象。
            nxt = matches[i + 1].start() if i + 1 < len(matches) else len(text)
            tail = text[m.end(): min(m.end() + 600, nxt)]

            stage = None
            ms = RE_STAGE.search(tail)
            if ms:
                stage = ms.group(1)

            deps = []
            md = RE_DEPS.search(tail)
            if md:
                for tok in md.group(1).split(","):
                    tok = tok.strip()
                    if re.fullmatch(r"SA_ID_\w+", tok):
                        deps.append(tok)
            else:
                ma = RE_DEPS_ARRAY.search(tail)
                if ma:
                    ARRAY_DEPS.setdefault(idname, []).append(
                        f"{os.path.relpath(path, ROOT)}: .deps = {ma.group(1)}")

            svcs.setdefault(idname, {"stage": stage, "deps": deps,
                                     "file": os.path.relpath(path, ROOT)})
            if stage and svcs[idname]["stage"] is None:
                svcs[idname]["stage"] = stage
            if deps:
                svcs[idname]["deps"] = deps
    return svcs


def find_cycles(graph):
    WHITE, GRAY, BLACK = 0, 1, 2
    color = {k: WHITE for k in graph}
    stack, cycles = [], []

    def dfs(u):
        color[u] = GRAY
        stack.append(u)
        for v in graph.get(u, []):
            if v not in color:
                continue          # 引用未定义的 ID 由另一条检查负责
            if color[v] == GRAY:
                i = stack.index(v)
                cycles.append(stack[i:] + [v])
            elif color[v] == WHITE:
                dfs(v)
        stack.pop()
        color[u] = BLACK

    for node in list(graph):
        if color[node] == WHITE:
            dfs(node)
    return cycles


def main():
    verbose = "--verbose" in sys.argv or "-v" in sys.argv

    if not os.path.isfile(IDS_H):
        return die(f"找不到 {IDS_H}")

    ids = parse_ids(read(IDS_H))
    if not ids:
        return die("samgr_ids.h 里没解析到任何 SA_ID_*（格式变了？）")

    problems = []
    check_ids(ids, problems)

    svcs = parse_services()

    # ── 2. deps 引用必须已定义 ──
    graph = {}
    for name, info in svcs.items():
        graph[name] = info["deps"]
        for d in info["deps"]:
            if d not in ids:
                problems.append(f"{info['file']}: {name} 的 deps 引用了未定义的 {d}")

    # ── 3. 无环 ──
    cycles = find_cycles(graph)
    for cyc in cycles:
        problems.append("依赖环：" + " → ".join(cyc))

    # ── 4. stage 单调 ──
    for name, info in svcs.items():
        st = info["stage"]
        if st is None or st not in STAGE_ORDER:
            continue
        for d in info["deps"]:
            ds = svcs.get(d, {}).get("stage")
            if ds is None or ds not in STAGE_ORDER:
                continue
            if STAGE_ORDER[ds] > STAGE_ORDER[st]:
                problems.append(
                    f"stage 倒置：{name}（{st}）依赖 {d}（{ds}），"
                    f"被依赖者起得更晚，run_stage 走完也起不来")

    # ── 输出 ──
    n_deps = sum(len(v["deps"]) for v in svcs.values())
    print(f"[deps] SA ID {len([k for k in ids if not k.endswith('_HI')])} 个 · "
          f"注册点 {len(svcs)} 处 · 依赖边 {n_deps} 条")

    for name, notes in ARRAY_DEPS.items():
        print(f"[deps] 注意：{name} 用了数组式 deps（{'; '.join(notes)}），"
              f"本脚本不解析，环/stage 需人工确认")

    if verbose:
        for name in sorted(svcs):
            info = svcs[name]
            print(f"[deps]   {name:<16} stage={info['stage'] or '?':<8} "
                  f"deps={info['deps'] or '-'}")

    if problems:
        for p in problems:
            print(f"[deps] ✘ {p}", file=sys.stderr)
        print(f"[deps] 共 {len(problems)} 个问题", file=sys.stderr)
        return 1

    if n_deps == 0:
        print("[deps] 当前没有任何服务声明 deps —— 图是空的。"
              "这不算错，但意味着环检测此刻没有防线，"
              "等第一批 AUTO 服务接入 deps 后才会真正生效。")
    print("[deps] ✔ ID 表自洽 · deps 引用有定义 · 无环 · stage 单调")
    return 0


if __name__ == "__main__":
    sys.exit(main())
