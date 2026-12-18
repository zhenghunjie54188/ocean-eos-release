#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_sym_subsys.py —— 子系统越权的**符号级**检查（补 §12「D2 的符号级检查」）

为什么静态 include 检查不够
--------------------------
`check_substems.py` 查的是"有没有 #include 别集的私有头"。绕过去太容易：

    /* 胶水文件里转发一下 */
    extern int kv_internal_flush(void);     /* 不 include，直接声明 */

这条线在 include 级完全干净，但在链接级就是"runtime 集直接调了 enhanced 集的
内部函数"。V0.7 §12 把这条列为未做项，理由是"静态查不出能编过但语义越权"。
符号级能查出**其中可观的一类**：跨集引用私有符号。

查什么
------
对每个集的每个 .o：
  * 取它**未定义**的全局符号（U）；
  * 若该符号由**另一个集**定义，且不在 `foundation/include/*.h` 的公开声明里
    → 判为越权。

公开符号的判定故意**宽松**（头文件里出现过的标识符都算公开），因为这里的
误报成本高于漏报：一条假红会让人开始给脚本加白名单，而白名单一旦开门，
真问题也会从门里过去。宁可少报。

前提
----
需要一次 ARM 构建的中间产物（.obj）。native 构建的 .o 也能用，只是符号名在
某些平台带前导下划线，脚本里已做过归一化。缺产物时**返回 2（缺前提）**，
而不是返回 0 假装通过 —— "没验" 与 "验过且通过" 必须能区分。

用法
----
    bash tools/trim_matrix.sh --stage base        # 先产出 build/trim/base
    python3 tools/check_sym_subsys.py
    python3 tools/check_sym_subsys.py --obj-dir build/native/CMakeFiles/eos_fnd.dir

退出码：0 无越权；1 有越权；2 缺前提（无 .obj / 无 nm / 无清单）。
"""

import glob
import json
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUBSYS_DIR = os.path.join(ROOT, "foundation", "subsystems")
INC_DIR = os.path.join(ROOT, "foundation", "include")

DEFAULT_OBJ_DIR = os.path.join(
    ROOT, "build", "trim", "base", "CMakeFiles", "eos_fnd.dir", "foundation", "src")

# 下层符号：这些不是"集"，是 KAL / HDI / libc，跨集引用它们本来就合法
LOWER_PREFIX = ("osal_", "kal_", "hdf_", "vTask", "xTask", "pvPort", "malloc",
                "free", "memcpy", "memset", "memcmp", "str", "snprintf", "printf",
                "__", "_", "memmove", "abs", "rand")

IDENT = re.compile(r"[A-Za-z_][A-Za-z0-9_]{2,}")


def is_internal_src(src):
    """该源文件是否属于 foundation/src 的实现文件（含未登记进四集的胶水文件）。"""
    return os.path.isfile(os.path.join(ROOT, "foundation", "src", src))


def load_sets():
    """返回 {源文件名: 集名}。src 里只有文件名（如 samgr.c）。"""
    mapping, sets = {}, {}
    for path in sorted(glob.glob(os.path.join(SUBSYS_DIR, "*.json"))):
        with open(path, "r", encoding="utf-8") as f:
            d = json.load(f)
        name = d.get("set") or os.path.splitext(os.path.basename(path))[0]
        sets[name] = []
        for m in d.get("members", []):
            for src in m.get("src", []):
                mapping[src] = name
                sets[name].append(src)
    return mapping, sets


def public_symbols():
    """公开头里出现过的所有标识符（宽松白名单）。"""
    pub = set()
    for path in glob.glob(os.path.join(INC_DIR, "*.h")):
        with open(path, "r", encoding="utf-8", errors="replace") as f:
            text = f.read()
        text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)   # 去块注释
        text = re.sub(r"//[^\n]*", " ", text)               # 去行注释
        pub.update(IDENT.findall(text))
    return pub


def find_nm():
    for cand in ("arm-none-eabi-nm", "nm"):
        p = shutil.which(cand)
        if p:
            return p
    return None


def nm_symbols(nm, obj):
    """返回 (未定义全局集合, 定义全局集合)。只取全局符号（大写类型）。"""
    try:
        out = subprocess.run([nm, "-g", obj], capture_output=True, text=True,
                             timeout=60)
    except (OSError, subprocess.SubprocessError):
        return None, None
    if out.returncode != 0:
        return None, None

    undef, defined = set(), set()
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        typ, name = parts[-2], parts[-1]
        # Mach-O / 某些目标会加单个前导下划线；__ 开头的（编译器内部符号）
        # 保持原样。ARM ELF 两边都没有前缀，这段只是让脚本在别的平台不误报。
        if not name.startswith("__"):
            name = name.lstrip("_")
        if typ == "U":
            undef.add(name)
        elif typ.isupper():
            defined.add(name)
    return undef, defined


def main():
    obj_dir = DEFAULT_OBJ_DIR
    if "--obj-dir" in sys.argv:
        i = sys.argv.index("--obj-dir")
        if i + 1 < len(sys.argv):
            obj_dir = sys.argv[i + 1]
        else:
            print("[sym] ✘ --obj-dir 后面要跟目录", file=sys.stderr)
            return 2

    if not os.path.isdir(obj_dir):
        print(f"[sym] 缺少中间产物：{os.path.relpath(obj_dir, ROOT)}\n"
              f"      先跑 bash tools/trim_matrix.sh --stage base，"
              f"或用 --obj-dir 指定别的构建目录", file=sys.stderr)
        return 2

    objs = glob.glob(os.path.join(obj_dir, "*.obj")) + \
           glob.glob(os.path.join(obj_dir, "*.o"))
    if not objs:
        print(f"[sym] 目录里没有 .obj/.o：{obj_dir}", file=sys.stderr)
        return 2

    nm = find_nm()
    if nm is None:
        print("[sym] 找不到 nm（arm-none-eabi-nm 或 nm）", file=sys.stderr)
        return 2

    src2set, sets = load_sets()
    if not src2set:
        print("[sym] 没读到子系统清单（foundation/subsystems/*.json）", file=sys.stderr)
        return 2

    pub = public_symbols()

    # 第一遍：谁定义了谁
    owner = {}
    per_obj = {}
    for obj in sorted(objs):
        undef, defined = nm_symbols(nm, obj)
        if undef is None:
            continue
        base = os.path.basename(obj)
        src = re.sub(r"\.(c|cc|cpp)\.(obj|o)$", r".\1", base)
        src = re.sub(r"\.(obj|o)$", "", src)
        per_obj[obj] = (src, undef, defined)
        for sym in defined:
            owner.setdefault(sym, src)

    violations = []
    checked = 0
    for obj, (src, undef, _d) in per_obj.items():
        my_set = src2set.get(src)
        if my_set is None:
            continue          # 不属于四集的文件（胶水/公开层）不判
        for sym in sorted(undef):
            owner_src = owner.get(sym)
            if owner_src is None:
                continue      # 来自库或下层，不判
            other = src2set.get(owner_src)
            if other == my_set:
                continue      # 同集内部引用合法
            if sym in pub:
                continue      # 公开 API：跨集调用是设计允许的
            if sym.startswith(LOWER_PREFIX):
                continue
            # owner 不属于任何集（胶水文件，如 bringup.c）时，只要它仍是
            # foundation/src 里的实现文件，集内引用它的私有符号同样算越权：
            # "没登记进清单" 不等于 "谁都能调"。
            if other is None and not is_internal_src(owner_src):
                continue
            where = other if other is not None else "胶水层"
            violations.append(
                f"{my_set}/{src} → {where}/{owner_src}：引用了非公开符号 {sym}")
        checked += 1

    print(f"[sym] 检查 {checked} 个目标文件 · 覆盖 {len(sets)} 个集 · "
          f"公开符号 {len(pub)} 个")
    if violations:
        for v in violations:
            print(f"[sym] ✘ {v}", file=sys.stderr)
        print(f"[sym] 共 {len(violations)} 处跨集私有符号引用", file=sys.stderr)
        return 1

    print("[sym] ✔ 无跨集私有符号引用（公开 API 与下层符号不计）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
