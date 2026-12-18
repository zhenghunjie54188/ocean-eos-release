#!/usr/bin/env bash
# perf_baseline.sh —— 性能基线采集（V0.9 / V9-4 L-4，Ubuntu VM native）
#
# 采集：上下文切换耗时 / tick 抖动（perf_test） + 启动耗时（eos_app [boot] t_ms）
# 用法：bash tools/perf_baseline.sh            # 需先构建过 build/native（或自动构建）
#       bash tools/perf_baseline.sh --no-build
# 输出：筛出的 [perf] / [boot] t_ms 原始行 + 追加到 build/perf_baseline.log
set -uo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2
NO_BUILD=0
[ "${1:-}" = "--no-build" ] && NO_BUILD=1

# 用例二进制随 tests/ 子目录落盘：build/<preset>/tests/<name>（eos_app 在 build/<preset>/）
PERF_BIN=build/native/tests/perf_test
APP_BIN=build/native/eos_app
[ -x build/native/perf_test ] && PERF_BIN=build/native/perf_test

if [ "$NO_BUILD" -eq 0 ] && [ ! -x "$PERF_BIN" ]; then
    cmake --preset native >/dev/null 2>&1 || { echo "cmake preset native 配置失败" >&2; exit 2; }
    cmake --build build/native -j"$(nproc 2>/dev/null || echo 4)" >/dev/null 2>&1 || {
        echo "native 构建失败：先跑 ./tools/eos build 看报错" >&2; exit 2; }
fi

OUT=build/perf_baseline.log
{
    echo "=== perf_baseline $(date -u +%Y-%m-%dT%H:%M:%SZ) host=$(uname -srm) ==="
    if [ -x "$PERF_BIN" ]; then
        "$PERF_BIN" 2>&1 | grep -E '^\[perf\]|^perf '
    else
        echo "[perf] 缺 $PERF_BIN（先构建 native：./tools/eos build）"
    fi
    if [ -x "$APP_BIN" ]; then
        "$APP_BIN" --ticks 1 2>&1 | grep -E '\[boot\] t_ms=|demo done' | head -2
    else
        echo "[boot] 缺 $APP_BIN（先构建 native：./tools/eos build）"
    fi
} | tee "$OUT"

echo ""
echo "已写入 $OUT（把这些行回填到 docs/output/developer/06-性能基线.md §3.1）"
