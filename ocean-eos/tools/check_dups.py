#!/usr/bin/env python3
"""check_dups.py —— 判「同一份实现是否被两个 TU 各收了一遍」

为什么需要它：
  S3a 的判据里有一条「无重复收录」。上一版是这么写的：

      arm-none-eabi-nm "$elf" | awk '$2=="t"{print $3}' | sort | uniq -d | wc -l

  这条**永远为真**：实测本仓库有 27 组同名 static 函数（crc32_of 三份、
  find 三份、rd_u32 三份…），全是源码层面的复制粘贴，从 V0.4 就存在，
  跟 V0.5 的结构重排毫无关系。判据因此变成「永远失败」，红得毫无信息量。

判据（不需要基线，也不需要两个版本都能构建）：
  源码里有 N 个文件各自定义了一个 static 函数 foo，链接后的 ELF 里就应该
  只有 ≤ N 份 foo。**ELF 份数 > 源码定义文件数**，只有一种解释：
  某个 TU 被编了两遍，或某份实现被两个 TU 各 include 了一次 —— 那才是
  真正的重复收录，吃掉的是实打实的 FLASH。

口径取舍：
  源码侧计数**故意取宽松上界**（`static ... name(` 出现即计，含声明、含
  #if 各分支，按文件去重）。宽松只会让「源码定义数」偏大，代价是可能漏报，
  换来的是绝不误报 —— 门禁假红比漏报更伤。漏掉的部分由 size_diff.sh 的
  符号级归因兜底（它会把「同名累加后变大」的符号单独列出来）。

用法：
  tools/check_dups.py --elf build/verify-arm-kal/eos_app.elf
  tools/check_dups.py --elf X --nm arm-none-eabi-nm --src kernel driver board apps
  tools/check_dups.py --selftest

退出码：0 无重复收录；1 有（见明细）；2 环境/参数错误（未做检查）。
"""

import argparse
import os
import re
import shutil
import subprocess
import sys

# 宽松匹配：`static [inline] <类型> name(`，不要求以 `{` 结尾（声明也算），
# 也不处理跨行参数列表 —— 见文件头「口径取舍」。
STATIC_RE = re.compile(
    r'^\s*static\s+(?:__inline\s+|inline\s+|const\s+|volatile\s+)*'
    r'[A-Za-z_][\w\s\*]*?\b([A-Za-z_]\w*)\s*\(',
    re.M,
)
# `static const int x = 1;` / `static uint8_t buf[8];` 这类不是函数，排除：
# 上面正则要求 name 后紧跟 `(`，已经排掉了。但 `static void (*fp)(void)` 会被
# 误抓成 fp —— 无害（只会让上界更大）。

SKIP_DIRS = {'.git', 'build', 'third_party', 'output', '.workbuddy', '__pycache__'}


def src_static_counts(srcs):
    """{符号名: 定义它的 .c 文件数}（按文件去重，取宽松上界）"""
    per_name = {}
    for root_dir in srcs:
        if not os.path.isdir(root_dir):
            continue
        for dirpath, dirnames, filenames in os.walk(root_dir):
            dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
            for fn in filenames:
                if not fn.endswith('.c'):
                    continue
                path = os.path.join(dirpath, fn)
                try:
                    with open(path, 'r', encoding='utf-8', errors='ignore') as f:
                        text = f.read()
                except OSError:
                    continue
                for m in STATIC_RE.finditer(text):
                    per_name.setdefault(m.group(1), set()).add(
                        os.path.normpath(path))
    return {k: len(v) for k, v in per_name.items()}


def elf_local_text(nm, elf):
    """{符号名: [(size, count)]} —— 只取小写 t（local text）

    nm --print-size --radix=d 输出：addr size type name（NF==4）
    同名多份会输出多行，这里按名字聚合，并把 size 一起带上：
    两份 size 不同说明是两个**不同实现**恰好同名，不是重复收录。
    """
    try:
        out = subprocess.run([nm, '--print-size', '--radix=d', elf],
                             capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError) as e:
        raise RuntimeError('nm 执行失败：%s' % e)
    if out.returncode != 0:
        raise RuntimeError('nm 返回 %d：%s' % (out.returncode, out.stderr.strip()[:200]))

    per_name = {}
    for line in out.stdout.splitlines():
        parts = line.split()
        if len(parts) < 4 or not parts[1].isdigit():
            continue
        size, typ, name = int(parts[1]), parts[2], parts[3]
        if typ != 't':
            continue
        per_name.setdefault(name, []).append(size)
    return per_name


def analyse(elf_map, src_map):
    """返回 (groups, dups)

    groups: [(name, elf_count, src_count, size, kind)]  —— 全部多份同名符号
    dups  : groups 中 elf_count > src_count 的那些（真重复收录）
    kind  : 'dup'（疑似重复收录）/ 'same-src'（同名同源，正常）/ 'diff-size'（同名不同实现）
    """
    groups, dups = [], []
    for name, sizes in sorted(elf_map.items()):
        if len(sizes) < 2:
            continue
        src_n = src_map.get(name, 0)
        uniq = sorted(set(sizes))
        if len(uniq) > 1:
            kind = 'diff-size'
            size = 0
        elif src_n and len(sizes) > src_n:
            kind = 'dup'
            size = uniq[0]
        else:
            kind = 'same-src'
            size = uniq[0]
        row = (name, len(sizes), src_n, size, kind)
        groups.append(row)
        if kind == 'dup':
            dups.append(row)
    return groups, dups


def main(argv=None):
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument('--elf')
    ap.add_argument('--nm', default='arm-none-eabi-nm')
    ap.add_argument('--src', nargs='+',
                    default=['kernel', 'driver', 'board', 'apps', 'components'])
    ap.add_argument('--top', type=int, default=15)
    ap.add_argument('--selftest', action='store_true')
    args = ap.parse_args(argv)

    if args.selftest:
        return selftest()

    if not args.elf:
        print('[dup] 需要 --elf', file=sys.stderr)
        return 2
    if not os.path.isfile(args.elf):
        print('[dup] ELF 不存在：%s' % args.elf, file=sys.stderr)
        return 2
    nm = shutil.which(args.nm)
    if not nm:
        print('[dup] 找不到 %s（apt install gcc-arm-none-eabi）' % args.nm, file=sys.stderr)
        return 2

    try:
        elf_map = elf_local_text(nm, args.elf)
    except RuntimeError as e:
        print('[dup] %s' % e, file=sys.stderr)
        return 2
    src_map = src_static_counts(args.src)

    groups, dups = analyse(elf_map, src_map)

    print('[dup] ELF local text 符号 %d 个；多份同名 %d 组；源码侧同名定义 %d 个'
          % (len(elf_map), len(groups), len(src_map)))
    if groups:
        print('[dup] 明细（ELF 份数 vs 源码定义文件数）：')
        shown = sorted(groups, key=lambda r: (-r[1] * max(r[3], 1), r[0]))[:args.top]
        for name, n_elf, n_src, size, kind in shown:
            tag = {'dup': '重复收录', 'same-src': '同源多份（正常）',
                   'diff-size': '同名不同实现（正常）'}[kind]
            print('  %-26s ELF x%d  源码 x%d  %4d B/份  %s'
                  % (name, n_elf, n_src, size, tag))
        if len(groups) > len(shown):
            print('  …（另有 %d 组，--top 调整）' % (len(groups) - len(shown)))

    if dups:
        # 浪费 = 超出源码定义数的那几份，不是 (n-1) 份 —— 源码本来就有 N 份是应该的
        waste = sum((n - s) * sz for _, n, s, sz, _ in dups)
        print('[dup] 判定：发现 %d 处编译期重复收录，白吃 FLASH ≥ %d B'
              % (len(dups), waste))
        print('DUP_COUNT=%d' % len(dups))
        print('DUP_WASTE=%d' % waste)
        return 1

    print('[dup] 判定：无重复收录（ELF 份数均未超过源码定义数）')
    print('DUP_COUNT=0')
    print('DUP_WASTE=0')
    return 0


def selftest():
    """不依赖 arm 工具链：直接喂构造数据，验证判定逻辑"""
    cases = [
        # (名字, ELF sizes, 源码定义文件数, 期望 kind)
        ('crc32_of', [120, 120, 120], 3, 'same-src'),   # 三份源码各一份 → 正常
        ('find',     [60, 60, 60],   3, 'same-src'),
        ('foo',      [88, 88, 88],   2, 'dup'),         # ELF 3 份，源码 2 份 → 重复
        ('bar',      [40, 56],       2, 'diff-size'),   # 同名不同实现 → 正常
        ('baz',      [72, 72],       1, 'dup'),         # 一个源文件被编两遍
    ]
    ok = True
    for name, sizes, src_n, want in cases:
        groups, dups = analyse({name: sizes}, {name: src_n})
        got = groups[0][4]
        flag = 'ok ' if got == want else 'FAIL'
        if got != want:
            ok = False
        print('  [%s] %-10s ELF x%d 源码 x%d → %-11s（期望 %s）'
              % (flag, name, len(sizes), src_n, got, want))

    # 全局浪费口径：foo 多 1 份 ×88 + baz 多 1 份 ×72 = 160
    groups, dups = analyse(
        {'crc32_of': [120] * 3, 'foo': [88] * 3, 'baz': [72] * 2},
        {'crc32_of': 3, 'foo': 2, 'baz': 1})
    waste = sum((n - s) * sz for _, n, s, sz, _ in dups)
    if waste != 160:
        ok = False
    print('  [%s] 浪费口径  %d B（期望 160）' % ('ok ' if waste == 160 else 'FAIL', waste))

    print('[dup] 自测：%s' % ('全部通过' if ok else '有失败项'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
