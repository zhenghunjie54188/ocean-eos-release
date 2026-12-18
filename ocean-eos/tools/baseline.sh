#!/usr/bin/env bash
#
# baseline.sh —— 重构基线抓取（V0.5 W0 / D-V5-9）
#
# 为什么必须先有这个：V0.5 是纯结构重构，"行为零变化"必须有可对比的基线。
# 从 V0.3 起 ELF 只被 size 量过，从来没跑过 —— 没有基线的重构等于没有验收。
#
# 抓三样东西，写进一份可 diff 的文本：
#   1. 用例清单（ctest -N，含名字顺序）
#   2. 体积（ARM 目标：size 出来的 text/data/bss，由 size_budget.py 汇总）
#   3. 目录结构指纹（两子系统的目录/文件数与声明数）
#
# 用法：
#   tools/baseline.sh                # 抓当前树 → docs/releases/baseline-<日期>.txt
#   tools/baseline.sh -o after.txt   # 指定输出（重构后对比：diff 两份）
#
# 依赖：cmake / ninja（或 make）/ python3+PyYAML。ARM 体积需要 arm-none-eabi 工具链，
# 缺工具链时该段标 SKIP，不静默省略 —— 空段落比错误数字更危险。

set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=""
while getopts "o:" opt; do
    case $opt in
        o) OUT=$OPTARG ;;
        *) echo "用法: $0 [-o 输出文件]" >&2; exit 2 ;;
    esac
done
[ -n "$OUT" ] || OUT="$ROOT/docs/releases/baseline-$(date +%Y%m%d-%H%M).txt"

PY=${PYTHON:-python3}
cd "$ROOT" || exit 1

{
    echo "# OCEAN_eOS 基线"
    echo "date    : $(date -Iseconds)"
    echo "commit  : $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
    echo "dirty   : $(git status --porcelain 2>/dev/null | wc -l) 个改动文件"
    echo

    echo "## 1. 结构指纹"
    for d in kernel driver foundation components tests; do
        n=$(find "$d" -type f \( -name '*.c' -o -name '*.h' \) 2>/dev/null | wc -l)
        echo "$d: $n 文件"
    done
    echo "bundle.json: $(find . -name bundle.json -not -path './third_party/*' -not -path './build/*' | wc -l) 个"
    echo

    echo "## 2. 用例清单"
    for preset in native freertos_posix; do
        bd="build/base-$preset"
        cmake -S . -B "$bd" -DOS_TARGET="$preset" -DBOARD=host >/dev/null 2>&1 \
            && cmake --build "$bd" -j"$(nproc 2>/dev/null || echo 4)" >/dev/null 2>&1
        if [ -d "$bd" ]; then
            echo "[$preset]"
            ( cd "$bd" && ctest -N 2>/dev/null | sed -n 's/^  Test *#[0-9]*: /  /p' )
        else
            echo "[$preset] CONFIGURE-FAIL"
        fi
        echo
    done

    echo "## 3. 体积（ARM）"
    if command -v arm-none-eabi-size >/dev/null 2>&1; then
        bd="build/base-freertos"
        cmake -S . -B "$bd" -DOS_TARGET=freertos -DBOARD=stm32f4ve-devebox \
              -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi.cmake >/dev/null 2>&1 \
            && cmake --build "$bd" -j"$(nproc 2>/dev/null || echo 4)" >/dev/null 2>&1
        elf=$(find "$bd" -maxdepth 4 -name 'eos_app' -o -maxdepth 4 -name '*.elf' | head -1)
        if [ -n "$elf" ]; then
            "$PY" tools/size_budget.py --elf "$elf" --no-history 2>&1 | sed 's/^/  /'
        else
            echo "  SKIP：freertos 目标未产出 ELF（原因见构建日志，不要记为 0）"
        fi
    else
        echo "  SKIP：无 arm-none-eabi-size（未量体积，不要把它当成 0）"
    fi
} > "$OUT" 2>&1

echo "[baseline] 已写入 $OUT"
