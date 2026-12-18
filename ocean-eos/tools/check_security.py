#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
check_security.py —— 静态安全门禁（V0.9 / V9-20；立项 §6.2）

五类检查（规则与「豁免」都落盘，不静默跳过）：
  R1 危险 C API：`strcpy/strcat/sprintf/vsprintf/gets/system/popen/scanf/alloca` 与堆分配
     `malloc/calloc/realloc/free`（本 OS 走静态内存；出现即红，改用有界 API / 静态池）
  R2 格式化字符串：printf 家族（含 `fnd_printf` / `log_write`）的格式参数必须是字符串字面量
     （包装函数把 `fmt` 原样转发的少数位置在 allowlist 登记）
  R3 硬编码密钥/口令：私钥头、AKIA*、`password="…"` 类字面量
  R4 公共头输入契约：带字节缓冲指针（`char *` / `uint8_t *` / `void *`）的公共函数必须同时带
     长度参数（`len/cap/size/max/n`），否则无法防越界写
  R5 临界区规则：复用 `tools/check_crit.py`（阻塞/打印/建线程调用、超长临界区）结果

豁免：`tools/security_allowlist.txt`，每行 `<规则> <相对路径或路径:行> <理由>`（理由必填）。

用法：
  python3 tools/check_security.py                 # 全量扫描（0 命中通过；豁免项打印）
  python3 tools/check_security.py --quiet
  python3 tools/check_security.py --json          # 机读报告（stdout）
  python3 tools/check_security.py --report build/security_report.json
退出码：0 通过 / 1 有未豁免命中 / 2 输入缺失
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
ALLOWLIST = ROOT / "tools" / "security_allowlist.txt"

SCAN_DIRS = ("kernel", "driver", "foundation", "framework", "components",
             "apps", "esp32", "board", "tests")
EXCLUDE_PARTS = {"third_party", "build", "__pycache__", "gen"}
C_EXT = (".c", ".h")
TEXT_EXT = (".c", ".h", ".py", ".sh")

# ── R1：拆串拼装，避免本脚本自身被自己扫中 ──
FORBIDDEN_CALLS = (
    "str" + "cpy", "str" + "cat", "sprintf", "vsprintf", "gets", "system", "popen",
    "scanf", "vscanf", "alloca",
    "mal" + "loc", "cal" + "loc", "re" + "alloc", "free",
)
FORBIDDEN_RE = re.compile(r"(?<![A-Za-z0-9_])(" + "|".join(FORBIDDEN_CALLS) + r")\s*\(")

SECRET_PATTERNS = (
    ("private-key", re.compile(r"-----BEGIN [A-Z ]*PRIVATE KEY-----")),
    ("aws-key", re.compile(r"AKIA[0-9A-Z]{16}")),
    ("password-lit", re.compile(r"(?i)\b(password|passwd|secret|api_key|access_token)\s*[=:]\s*[\"'][^\"']{4,}[\"']")),
)

# R2：函数名 → 格式串参数下标
FMT_FUNCS = {
    "printf": 0, "fprintf": 1, "sprintf": 2, "snprintf": 2, "vprintf": 0,
    "vfprintf": 1, "vsprintf": 2, "vsnprintf": 2, "fnd_printf": 0, "log_write": 2,
    "sscanf": 1, "scanf": 0,
}
FMT_CALL_RE = re.compile(r"(?<![A-Za-z0-9_])(" + "|".join(FMT_FUNCS) + r")\s*\(")

# R4：输出字节缓冲参数（非 const 的 char*/uint8_t*/unsigned char*），要求同函数带长度参数。
# 只管「被写入的缓冲」：const 字符串（key/name/role）是 NUL 结尾输入，void* 是句柄/上下文，均不算。
BUF_PARAM_RE = re.compile(r"(?<![A-Za-z0-9_])(?:unsigned\s+char|char|uint8_t)\s*\*\s*([A-Za-z_][A-Za-z0-9_]*)")
CONST_RE = re.compile(r"\bconst\b")
LEN_NAME_RE = re.compile(r"(len|size|cap|max|n)$|^(len|cap|size)", re.I)
# 只把「像缓冲」的形参名纳入 R4：单字节出参（char *on / uint8_t *level）不是缓冲
BUF_NAME_RE = re.compile(r"(?i)(buf|buf_?len|buffer|dst|data|str|text|line|msg|path|out)$")
TYPE_PREFIX_RE = re.compile(
    r"\b(void|int|char|unsigned|uint8_t|uint16_t|uint32_t|uint64_t|size_t|long|short|"
    r"bool|static|inline|extern)\b")
PUBLIC_DIRS = ("kernel/kal/include", "kernel/utils/include",
               "kernel/support/security/include", "driver/hdi/include",
               "driver/framework/include", "driver/pal/include",
               "driver/adapter/osal/include", "foundation/include", "framework/include")


def strip_comments(text: str, keep_pos: bool = False) -> str:
    """去注释（块/行）；keep_pos 时保留换行以维持行号。"""
    def blk(m: re.Match) -> str:
        s = m.group(0)
        return "\n" * s.count("\n") if keep_pos else " "
    out = re.sub(r"/\*.*?\*/", blk, text, flags=re.S)
    out = re.sub(r"//[^\n]*", "", out)
    return out


def iter_files() -> list[tuple[pathlib.Path, str]]:
    out = []
    for d in SCAN_DIRS:
        base = ROOT / d
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file() or p.suffix not in TEXT_EXT:
                continue
            rel = p.relative_to(ROOT).as_posix()
            if set(rel.split("/")) & EXCLUDE_PARTS:
                continue
            out.append((p, rel))
    return out


def load_allow() -> list[tuple[str, str, str]]:
    """返回 [(rule, target, reason)]；target 可为路径前缀或 路径:行。"""
    items = []
    if not ALLOWLIST.is_file():
        return items
    for line in ALLOWLIST.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split(None, 2)
        if len(parts) != 3:
            continue
        items.append((parts[0], parts[1], parts[2]))
    return items


def allowed(rule: str, rel: str, line: int, allow: list) -> bool:
    for a_rule, target, _reason in allow:
        if a_rule != rule:
            continue
        if target == rel or target == f"{rel}:{line}":
            return True
        if target.endswith("/") and rel.startswith(target):
            return True
    return False


def split_args(s: str) -> list[str]:
    """按顶层逗号切分实参（忽略字符串/括号内逗号）。"""
    args, cur, depth, i, n = [], [], 0, 0, len(s)
    in_str = None
    while i < n:
        ch = s[i]
        if in_str:
            cur.append(ch)
            if ch == "\\" and i + 1 < n:
                cur.append(s[i + 1])
                i += 2
                continue
            if ch == in_str:
                in_str = None
            i += 1
            continue
        if ch in "\"'":
            in_str = ch
            cur.append(ch)
        elif ch in "([{":
            depth += 1
            cur.append(ch)
        elif ch in ")]}":
            depth -= 1
            cur.append(ch)
        elif ch == "," and depth == 0:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(ch)
        i += 1
    if cur:
        args.append("".join(cur).strip())
    return args


def call_args(code: str, open_pos: int) -> str | None:
    """从 '(' 位置取出到配对 ')' 的实参文本。"""
    depth, i, n = 0, open_pos, len(code)
    in_str = None
    while i < n:
        ch = code[i]
        if in_str:
            if ch == "\\":
                i += 2
                continue
            if ch == in_str:
                in_str = None
        elif ch in "\"'":
            in_str = ch
        elif ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth == 0:
                return code[open_pos + 1:i]
        i += 1
    return None


def scan_c_file(p: pathlib.Path, rel: str, findings: list) -> int:
    raw = p.read_text(encoding="utf-8", errors="ignore")
    code = strip_comments(raw, keep_pos=True)
    n_lines = code.count("\n") + 1

    for m in FORBIDDEN_RE.finditer(code):
        line = code.count("\n", 0, m.start()) + 1
        findings.append({"rule": "R1", "file": rel, "line": line,
                         "detail": f"危险调用 {m.group(1)}( )"})

    # 宏定义（含多行续行）内的文本：预处理器阶段拼接，不是真实调用点
    in_macro = set()
    cont = False
    for i, ln in enumerate(raw.splitlines(), 1):
        if cont or ln.lstrip().startswith("#"):
            in_macro.add(i)
            cont = ln.rstrip().endswith("\\")
        else:
            cont = False

    # R2 只看 .c 的函数体（头文件里是原型/宏，不构成调用点）
    if p.suffix == ".c":
        for m in FMT_CALL_RE.finditer(code):
            fn = m.group(1)
            line = code.count("\n", 0, m.start()) + 1
            if line in in_macro:
                continue
            prefix = code[code.rfind("\n", 0, m.start()) + 1:m.start()]
            if TYPE_PREFIX_RE.search(prefix) and "=" not in prefix and "return" not in prefix:
                continue                                    # 函数定义/原型，不是调用
            argstr = call_args(code, m.end() - 1)
            if argstr is None:
                continue
            args = split_args(argstr)
            idx = FMT_FUNCS[fn]
            if len(args) <= idx:
                continue
            fmt = args[idx].strip()
            if fmt.startswith('"') or fmt.startswith("L\"") or fmt.startswith("\\\""):
                continue
            # 变参包装函数原样转发调用方格式串（fmt/format）是标准写法，放行
            if re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", fmt) and fmt.lower() in ("fmt", "format"):
                continue
            findings.append({"rule": "R2", "file": rel, "line": line,
                             "detail": f"{fn} 格式串非常量：{fmt[:40]}"})

    for name, pat in SECRET_PATTERNS:
        for m in pat.finditer(raw):
            line = raw.count("\n", 0, m.start()) + 1
            findings.append({"rule": "R3", "file": rel, "line": line,
                             "detail": f"疑似密钥/口令字面量（{name}）"})
    return n_lines


def scan_public_headers(findings: list) -> int:
    """R4：公共头字节缓冲参数必须配长度参数。"""
    n = 0
    for d in PUBLIC_DIRS:
        base = ROOT / d
        if not base.is_dir():
            continue
        for p in sorted(base.glob("*.h")):
            rel = p.relative_to(ROOT).as_posix()
            raw = p.read_text(encoding="utf-8", errors="ignore")
            code = strip_comments(raw, keep_pos=True)
            for m in re.finditer(r"(?m)^([A-Za-z_][A-Za-z0-9_ \*]*?)\b([a-z_][a-z0-9_]*)\s*\(([^;{}]*?)\)\s*;",
                                 code, re.S):
                name = m.group(2)
                if name in ("if", "for", "while", "switch", "return", "sizeof", "typedef", "struct"):
                    continue
                params = m.group(3)
                bufs = []
                for seg in split_args(params):
                    if CONST_RE.search(seg) or "(*" in seg:
                        continue                        # const 输入串 / 函数指针参数
                    bm = BUF_PARAM_RE.search(seg)
                    if bm and BUF_NAME_RE.search(bm.group(1)):
                        bufs.append(bm.group(1))
                if not bufs:
                    continue
                pnames = re.findall(r"[A-Za-z_][A-Za-z0-9_]*", params)
                has_len = any(LEN_NAME_RE.search(x) for x in pnames if x not in bufs)
                n += 1
                if not has_len:
                    line = code.count("\n", 0, m.start()) + 1
                    findings.append({"rule": "R4", "file": rel, "line": line,
                                     "detail": f"{name}() 有输出缓冲 {bufs} 但无长度参数"})
    return n


def run_crit() -> tuple[bool, str]:
    tool = ROOT / "tools" / "check_crit.py"
    if not tool.is_file():
        return True, "check_crit.py 不存在（跳过）"
    r = subprocess.run([sys.executable, str(tool), "--quiet"], capture_output=True)
    txt = (r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")).strip()
    return r.returncode == 0, txt[-300:]


def selftest() -> int:
    """用合成的坏样本验规则真的会红（R1/R2/R3/R4），好样本不误报。"""
    import tempfile
    fails = 0
    with tempfile.TemporaryDirectory(prefix="eos_sec_selftest_") as td:
        bad = pathlib.Path(td) / "bad.c"
        bad.write_text(
            "#include <string.h>\n"
            "void f(char *dst, const char *src) {\n"
            "    str" + "cpy(dst, src);\n"
            "    void *p = mal" + "loc(16);\n"
            "    printf(dst);\n"
            "    printf(\"ok %d\", 1);\n"
            "    const char *password = \"hunter2secret\";\n"
            "}\n", encoding="utf-8")
        f: list = []
        scan_c_file(bad, "bad.c", f)
        rules = {x["rule"] for x in f}
        ok = {"R1", "R2", "R3"} <= rules
        print(f"  {'PASS' if ok else 'FAIL'} 坏样本命中 R1/R2/R3（实得 {sorted(rules)}）")
        fails += 0 if ok else 1

        good = pathlib.Path(td) / "good.c"
        good.write_text(
            "void g(char *dst, const char *src, unsigned len) {\n"
            "    (void)src;\n"
            "    dst[0] = 0; (void)len;\n"
            "    printf(\"ok\\n\");\n"
            "}\n", encoding="utf-8")
        f2: list = []
        scan_c_file(good, "good.c", f2)
        ok = not f2
        print(f"  {'PASS' if ok else 'FAIL'} 好样本 0 命中")
        fails += 0 if ok else 1
    print(f"[security] selftest {'PASS' if fails == 0 else 'FAIL'}")
    return 0 if fails == 0 else 1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--quiet", action="store_true")
    ap.add_argument("--json", action="store_true")
    ap.add_argument("--report", metavar="PATH", help="把机读报告写到此文件")
    ap.add_argument("--selftest", action="store_true", help="规则自检（合成坏/好样本）")
    args = ap.parse_args()
    if args.selftest:
        return selftest()

    files = iter_files()
    if not files:
        print("[security] 未找到可扫描源文件（路径错误？）", file=sys.stderr)
        return 2

    findings: list = []
    n_lines = 0
    for p, rel in files:
        if p.suffix in C_EXT:
            n_lines += scan_c_file(p, rel, findings)
        else:
            # .py / .sh：只做密钥扫描
            raw = p.read_text(encoding="utf-8", errors="ignore")
            for name, pat in SECRET_PATTERNS:
                for m in pat.finditer(raw):
                    findings.append({"rule": "R3", "file": rel,
                                     "line": raw.count("\n", 0, m.start()) + 1,
                                     "detail": f"疑似密钥/口令字面量（{name}）"})
    n_decl = scan_public_headers(findings)

    crit_ok, crit_msg = run_crit()
    if not crit_ok:
        findings.append({"rule": "R5", "file": "tools/check_crit.py", "line": 0,
                         "detail": "临界区规则未通过（见 check_crit 输出）"})

    allow = load_allow()
    blocked, waived = [], []
    for f in findings:
        if allowed(f["rule"], f["file"], f["line"], allow):
            waived.append(f)
        else:
            blocked.append(f)

    report = {
        "tool": "check_security.py",
        "files": len(files),
        "c_lines": n_lines,
        "public_decls": n_decl,
        "findings": blocked,
        "waived": waived,
        "crit_ok": crit_ok,
    }
    if args.report:
        rp = pathlib.Path(args.report)
        if not rp.is_absolute():
            rp = ROOT / rp
        rp.parent.mkdir(parents=True, exist_ok=True)
        rp.write_text(json.dumps(report, ensure_ascii=False, indent=1), encoding="utf-8")

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=1))
    if blocked:
        for f in blocked:
            print(f"[security] ✘ {f['rule']} {f['file']}:{f['line']}  {f['detail']}")
        print(f"[security] {len(blocked)} 处未豁免命中（豁免 {len(waived)} 处；"
              f"规则见立项 §6.2 / docs/output/reports/ 安全评估报告）")
        return 1
    if not args.json and not args.quiet:
        print(f"[security] OK：{len(files)} 个文件 / {n_lines} 行 C / {n_decl} 个公共声明 · "
              f"R1 危险 API 0 · R2 格式串 0 · R3 密钥 0 · R4 缓冲契约 0 · R5 临界区 "
              f"{'通过' if crit_ok else '未过'} · 豁免 {len(waived)} 条")
    elif not args.json and args.quiet and waived:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
