#!/usr/bin/env bash
# run_chain_tests.sh —— 运行下行/上行链路集成测试并逐层留痕日志
#
# 用法：
#   bash tools/run_chain_tests.sh
# 前置：
#   cmake --preset native && cmake --build build/native -j"$(nproc)"
# 产物：
#   build/chain_logs/chain_down.log / chain_up.log（含每一步 [STEP n/7] 与 [LAYER] 痕迹）
set -uo pipefail
cd "$(dirname "$0")/.." || exit 2

BUILD=${EOS_BUILD_DIR:-build/native}
OUT=build/chain_logs
mkdir -p "$OUT"

fail=0
run_one() {
    local name="$1" bin="$2" log="$OUT/$1.log"
    echo "────────────────────────────────────────────────────────────"
    echo "[chain] $name : $bin"
    echo "────────────────────────────────────────────────────────────"
    if [ ! -x "$bin" ]; then
        echo "[chain] FAIL：缺少 $bin（先构建：cmake --preset native && cmake --build build/native -j\"\$(nproc)\"）"
        fail=1
        return 1
    fi
    "$bin" 2>&1 | tee "$log"
    local rc=${PIPESTATUS[0]}
    if [ "$rc" -eq 0 ]; then
        echo "[chain] $name PASS（日志：$log）"
    else
        echo "[chain] $name FAIL rc=$rc（日志：$log）"
        fail=1
    fi
    return 0
}

run_one chain_down "$BUILD/tests/chain_down_test"
run_one chain_up   "$BUILD/tests/chain_up_test"

echo "────────────────────────────────────────────────────────────"
if [ "$fail" -eq 0 ]; then
    echo "[chain] 两条链路测试全部通过。日志目录：$OUT"
else
    echo "[chain] 存在失败，见上面 FAIL 行与 $OUT/*.log"
fi
exit "$fail"
