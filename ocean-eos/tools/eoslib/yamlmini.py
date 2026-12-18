# -*- coding: utf-8 -*-
"""
yamlmini —— 极简 YAML 读取（迁移自 gen_board.py，唯一一份）

优先用 pyyaml；不可用时回退到内置的块风格子集解析器（只支持本仓库用到的写法：
注释、`k: v`、缩进嵌套、`- k: v` 列表项、`- item` 列表项；不支持锚点/多文档/
流式写法 `[a, b]` / `{a: 1}`）。
"""

from __future__ import annotations

import pathlib


def _coerce(v: str):
    v = v.strip()
    if v.startswith('"') and v.endswith('"') and len(v) >= 2:
        return v[1:-1]
    if v.startswith("'") and v.endswith("'") and len(v) >= 2:
        return v[1:-1]
    low = v.lower()
    if low in ("true", "yes"):
        return True
    if low in ("false", "no"):
        return False
    try:
        return int(v, 0)          # 支持 0x44
    except ValueError:
        return v


def _strip_comment(line: str) -> str:
    """去掉行尾 # 注释，但不动引号里的内容（路径里可能出现 #）。"""
    out, quote = [], None
    for ch in line:
        if quote:
            out.append(ch)
            if ch == quote:
                quote = None
        elif ch in "\"'":
            quote = ch
            out.append(ch)
        elif ch == "#":
            break
        else:
            out.append(ch)
    return "".join(out)


def _mini_yaml(text: str):
    """只支持：注释、`k: v`、缩进嵌套、`- k: v` / `- item` 列表项。"""
    lines = []
    for raw in text.splitlines():
        raw = _strip_comment(raw.replace("\t", "    "))
        if not raw.strip():
            continue
        lines.append(raw)

    def parse_block(idx: int, indent: int):
        """返回 (值, 下一行索引)。值可能是 dict 或 list。"""
        if idx >= len(lines):
            return {}, idx

        is_list = lines[idx].strip().startswith("- ")
        out = [] if is_list else {}

        while idx < len(lines):
            line = lines[idx]
            cur_indent = len(line) - len(line.lstrip())
            if cur_indent < indent:
                break
            if cur_indent > indent:
                raise ValueError(f"缩进异常：{line!r}")
            body = line.strip()

            if is_list:
                if not body.startswith("- "):
                    break
                item_body = body[2:].strip()
                item_indent = cur_indent + 2
                if ":" in item_body:
                    k, _, v = item_body.partition(":")
                    item = {}
                    if v.strip():
                        item[_coerce(k.strip())] = _coerce(v)
                        idx += 1
                    else:
                        idx += 1
                        val, idx = parse_block(idx, item_indent + 2)
                        item[_coerce(k.strip())] = val
                    # 同一列表项的后续键
                    while idx < len(lines):
                        nxt = lines[idx]
                        ni = len(nxt) - len(nxt.lstrip())
                        if ni != item_indent or nxt.strip().startswith("- "):
                            break
                        k2, _, v2 = nxt.strip().partition(":")
                        if v2.strip():
                            item[_coerce(k2.strip())] = _coerce(v2)
                            idx += 1
                        else:
                            idx += 1
                            val, idx = parse_block(idx, item_indent + 2)
                            item[_coerce(k2.strip())] = val
                    out.append(item)
                else:
                    out.append(_coerce(item_body))
                    idx += 1
            else:
                if body.startswith("- "):
                    break
                k, _, v = body.partition(":")
                if not v.strip():
                    idx += 1
                    val, idx = parse_block(idx, indent + 2)
                    out[_coerce(k.strip())] = val
                else:
                    out[_coerce(k.strip())] = _coerce(v)
                    idx += 1
        return out, idx

    val, _ = parse_block(0, 0)
    return val


def load_yaml_text(text: str):
    try:
        import yaml  # type: ignore
        return yaml.safe_load(text)
    except ImportError:
        return _mini_yaml(text)


def load_yaml(path: pathlib.Path):
    return load_yaml_text(pathlib.Path(path).read_text(encoding="utf-8"))
