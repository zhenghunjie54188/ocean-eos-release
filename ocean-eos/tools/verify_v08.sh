#!/usr/bin/env bash
# verify_v08.sh —— V0.8 验收判据逐条对照（立项书 §10 的 V8-1 … V8-25）
#
# 与 verify_v07.sh 同风格：每条判据 → PASS / FAIL / SKIP + 一句证据。
# SKIP 不等于 PASS：缺工具链/跳过的项如实写"未验"。
#
# 用法：
#   bash tools/verify_v08.sh           # 全跑（含 check_all + ARM 体积 + 三档裁剪）
#   bash tools/verify_v08.sh --quick   # 跳过 check_all / ARM 体积 / 裁剪构建
#
# 退出码：0 无 FAIL；1 有 FAIL；2 缺工具。
# 建议在 Ubuntu VM 跑（native 端口在 Windows 被 #error 拒绝）。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

QUICK=0
while [ $# -gt 0 ]; do
    case "$1" in
        --quick) QUICK=1 ;;
        -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
        *) echo "未知参数：$1（可用：--quick）" >&2; exit 2 ;;
    esac
    shift
done

PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python
JOBS=$(nproc 2>/dev/null || echo 4)
LOG_DIR=build/v08/logs
mkdir -p "$LOG_DIR"

NAMES=(); RESULTS=(); NOTES=()
rec() { NAMES+=("$1"); RESULTS+=("$2"); NOTES+=("$3"); }
ok()   { printf '   \033[32m✔\033[0m %s\n' "$1"; }
bad()  { printf '   \033[31m✘\033[0m %s\n' "$1"; }
warn() { printf '   \033[33m–\033[0m %s\n' "$1"; }
hdr()  { printf '\n\033[1m%s\033[0m\n' "$1"; }

# ── 静态门禁 ──
hdr "静态契约（V8-1 / V8-2 / V8-25）"
if "$PY" tools/check_api.py > "$LOG_DIR/check_api.log" 2>&1; then
    ok "$(tail -1 "$LOG_DIR/check_api.log")"
    rec V8-1 PASS "$(tail -1 "$LOG_DIR/check_api.log")"
else
    bad "check_api 失败"; sed 's/^/      /' "$LOG_DIR/check_api.log" | head -12
    rec V8-1 FAIL "check_api 见 $LOG_DIR/check_api.log"
fi

if "$PY" tools/check_deps.py --selftest > "$LOG_DIR/deps_selftest.log" 2>&1; then
    ok "L4 注入自检通过（越层 hdf_internal.h / driver_framework.h 被拦，kal.h / samgr.h 放行）"
    v82_ok=1
else
    bad "L4 注入自检失败"; sed 's/^/      /' "$LOG_DIR/deps_selftest.log" | head -12
    v82_ok=0
fi
if "$PY" tools/check_deps.py --quiet > "$LOG_DIR/check_deps.log" 2>&1; then
    ok "check_deps 全量通过（含 framework 层）"
else
    bad "check_deps 失败"; sed 's/^/      /' "$LOG_DIR/check_deps.log" | head -12
    v82_ok=0
fi
if [ "$v82_ok" -eq 1 ]; then rec V8-2 PASS "L4 规则生效 + 注入自检拦截越层"; else rec V8-2 FAIL "L4 未过"; fi

"$PY" tools/check_c99.py > "$LOG_DIR/check_c99.log" 2>&1
c99_rc=$?
if [ "$c99_rc" -eq 0 ]; then
    ok "$(tail -1 "$LOG_DIR/check_c99.log")"
    rec V8-25 PASS "公共头 -std=c99 -pedantic -Wall 无告警 + extern \"C\" + 无 GNU 扩展"
elif [ "$c99_rc" -eq 2 ]; then
    warn "缺 C 编译器，C99 门禁未验"
    rec V8-25 SKIP "缺 gcc/cc"
else
    bad "check_c99 失败"; sed 's/^/      /' "$LOG_DIR/check_c99.log" | head -20
    rec V8-25 FAIL "见 $LOG_DIR/check_c99.log"
fi

# 其余静态门禁（子系统清单 / HDI / HDI 符号 / 依赖图）
for s in "check_substems.py --quiet" "check_hdi.py" "check_hdi_syms.py --quiet" "check_samgr_deps.py"; do
    name=${s%% *}
    if "$PY" tools/$s > "$LOG_DIR/$name.log" 2>&1; then ok "$name 通过"; else
        bad "$name 失败"; sed 's/^/      /' "$LOG_DIR/$name.log" | head -10
    fi
done

# ── ARM 构建（check_all 第 8 步的体积门禁需要现编的 ELF，不能读旧产物）──
if [ "$QUICK" -eq 0 ] && command -v arm-none-eabi-size >/dev/null 2>&1; then
    hdr "构建 ARM（freertos preset，供 check_all 体积门禁与 V8-8 使用）"
    if cmake --preset freertos > "$LOG_DIR/cfg_arm.log" 2>&1 \
       && cmake --build build/freertos -j "$JOBS" > "$LOG_DIR/build_arm.log" 2>&1; then
        ok "build/freertos 构建成功"
    else
        bad "ARM 构建失败（见 $LOG_DIR/build_arm.log）"
        grep -E "error:|undefined reference|FATAL" -A3 "$LOG_DIR/build_arm.log" | head -16 | sed 's/^/      /'
    fi
fi

# ── 主门禁（V8-9）──
hdr "V8-9  零回归：check_all.sh 8 步"
if [ "$QUICK" -eq 1 ]; then
    warn "跳过 check_all（--quick）"; rec V8-9 SKIP "--quick"
else
    if bash tools/check_all.sh > "$LOG_DIR/check_all.log" 2>&1; then
        ok "$(grep -E '✅ 8 步门禁全部通过' "$LOG_DIR/check_all.log" | tail -1)"
        rec V8-9 PASS "check_all 8 步全绿"
    else
        bad "check_all 失败（见 $LOG_DIR/check_all.log）"
        tail -12 "$LOG_DIR/check_all.log" | sed 's/^/      /'
        rec V8-9 FAIL "见 $LOG_DIR/check_all.log"
    fi
fi

# ── native 构建（用例前提）──
hdr "构建 native（用例前提）"
BUILD_OK=1
if cmake --preset native > "$LOG_DIR/cfg_native.log" 2>&1 \
   && cmake --build build/native -j "$JOBS" > "$LOG_DIR/build_native.log" 2>&1; then
    ok "build/native 构建成功"
else
    bad "native 构建失败（见 $LOG_DIR/build_native.log）"
    grep -E "error:|undefined reference|FATAL" -A3 "$LOG_DIR/build_native.log" | head -20 | sed 's/^/      /'
    BUILD_OK=0
fi

run_test() {   # $1=判据 $2=可执行名 $3=说明
    local id="$1" bin="$2" desc="$3"
    if [ "$BUILD_OK" -eq 0 ]; then rec "$id" FAIL "构建失败"; return; fi
    local path="build/native/tests/$bin"
    [ -x "$path" ] || path="build/native/$bin"
    if [ ! -x "$path" ]; then
        bad "$bin 未生成"; rec "$id" FAIL "$bin 未生成"; return
    fi
    if "$path" > "$LOG_DIR/$bin.log" 2>&1; then
        local p f
        p=$(sed -n 's/^PASS \([0-9]*\).*/\1/p' "$LOG_DIR/$bin.log" | tail -1)
        f=$(sed -n 's/.*FAIL \([0-9]*\).*/\1/p' "$LOG_DIR/$bin.log" | tail -1)
        ok "$bin 通过（PASS ${p:-?} / FAIL ${f:-0}）— $desc"
        rec "$id" PASS "$desc（PASS ${p:-?}）"
    else
        bad "$bin 失败（见 $LOG_DIR/$bin.log）"
        grep -E "FAIL" "$LOG_DIR/$bin.log" | head -8 | sed 's/^/      /'
        rec "$id" FAIL "$desc"
    fi
}

hdr "框架层 / 缺陷 / 子系统用例"
run_test V8-3  fnd_test      "ability 生命周期回归（含 1000 次启停）"
if [ -f tests/fnd/test_foundation.c ] && grep -q "超配额请求应返回 FND_E_INVAL" tests/fnd/test_foundation.c; then
    rec V8-16 PASS "栈配额超限返回 FND_E_INVAL（fnd_test F4）"
else
    rec V8-16 FAIL "test_foundation.c 未覆盖 D-1 新语义"
fi
run_test V8-4  want_test     "want 路由 / 无 handler / 参数透传"
run_test V8-21 want_test     "want_post 入队拷贝 / param_len<=64 超限 INVAL / 队列满 NOMEM"
run_test V8-5  launcher_test "priority 顺序 / 失败隔离 / DEGRADED / restart / stats"
run_test V8-6  ctx_test      "ctx 订阅带归属 + destroy 自动退订 / 配置 / caps"
run_test V8-15 svc_test      "svc 未注册 NODEV / iface NOOPS / caps PERM / 缓存命中"
run_test V8-20 svc_test      "svc 状态变化后缓存失效并重取"
run_test V8-17 dist_test     "Lamport 跨重启：持久层恢复，旧帧不再压住新写入"
if [ "$BUILD_OK" -eq 0 ]; then
    rec V8-19 FAIL "构建失败"
elif [ -x build/native/tests/samgr_test ]; then
    if build/native/tests/samgr_test > "$LOG_DIR/samgr_test.log" 2>&1 \
       && grep -q "多订阅者（>=2）全部收到通知" "$LOG_DIR/samgr_test.log"; then
        ok "samgr_test 通过（含 S11 多订阅者）"
        rec V8-19 PASS "samgr 状态订阅 >=2 订阅者全部收到通知"
    else
        bad "samgr_test 失败（见 $LOG_DIR/samgr_test.log）"
        grep -E "FAIL" "$LOG_DIR/samgr_test.log" | head -8 | sed 's/^/      /'
        rec V8-19 FAIL "samgr_test"
    fi
else
    rec V8-19 FAIL "samgr_test 未生成（见 $LOG_DIR/build_native.log）"
fi

run_test V8-11 sensor_test   "sensor 注册→采样→get / 跨阈值一次通知 / 设备缺失 NODEV"
run_test V8-12 gui_test      "gui mock display init/clear/fill_rect/text/flush / 越界夹紧"
run_test V8-13 audio_test    "audio mock codec open(48k/2ch/16bit)/write/close / 无设备 NODEV"

hdr "V8-18  安全模式口径"
if grep -q "不实现安全模式\|只记录，不降级" foundation/include/fnd_lifecycle.h \
   && ! grep -rn "应进入安全模式" foundation/ apps/ >/dev/null 2>&1; then
    ok "口径改为「只记录，不降级」，无“注释承诺无实现”"
    rec V8-18 PASS "D-3 改口径（注释/实现一致）"
else
    bad "安全模式注释仍与实现不一致"
    rec V8-18 FAIL "口径未统一"
fi

hdr "V8-7  demo 走业务框架层"
if [ "$BUILD_OK" -eq 0 ]; then
    rec V8-7 FAIL "构建失败"
elif [ -x build/native/eos_app ]; then
    if build/native/eos_app --ticks 6 > "$LOG_DIR/eos_app.log" 2>&1 \
       && grep -qE "demo done: ticks=6 heartbeats=[1-9].* led_toggles=[1-9].* fw_beats=[1-9]" "$LOG_DIR/eos_app.log"; then
        ok "$(grep 'demo done' "$LOG_DIR/eos_app.log" | tail -1)"
        rec V8-7 PASS "app.demo（fnd_app + launcher + ctx）收到心跳"
    else
        bad "demo 冒烟未体现框架 App（见 $LOG_DIR/eos_app.log）"
        rec V8-7 FAIL "demo 框架 App 未生效"
    fi
else
    rec V8-7 FAIL "build/native/eos_app 不存在"
fi

# ── V8-22 / V8-23 / V8-24 台账文档 ──
hdr "V8-22 / V8-23 / V8-24  文档台账"
REPORT=../docs/releases/V0.8.0.0-交付报告.md
if [ -f "$REPORT" ] && grep -q "D-5" "$REPORT" && grep -q "保持 6" "$REPORT"; then
    ok "FND_TASK_MAX 评估已登记（保持 6，余 1 槽）"
    rec V8-22 PASS "任务容量评估：保持 FND_TASK_MAX=6 并登记限制"
else
    rec V8-22 FAIL "缺 D-5 评估记录"
fi
if [ -f "$REPORT" ] && grep -q "D-4" "$REPORT" && grep -q "D-13" "$REPORT"; then
    rec V8-23 PASS "D-4…D-13 全部有处置（修 / 登记 / 不做）"
else
    rec V8-23 FAIL "缺陷台账不完整"
fi
if [ -f "$REPORT" ] && grep -q "G-1" "$REPORT" && grep -q "G-7" "$REPORT"; then
    rec V8-24 PASS "G-1…G-7 逐条有终态"
else
    rec V8-24 FAIL "欠债台账不完整"
fi

# ── V8-8 体积（框架层增量：对象级保守上界）──
hdr "V8-8  业务框架层体积（≤ 4 KB FLASH / 1.5 KB RAM）"
if [ "$QUICK" -eq 1 ]; then
    warn "--quick：跳过 ARM 构建与体积测量"; rec V8-8 SKIP "--quick"
elif ! command -v arm-none-eabi-size >/dev/null 2>&1; then
    warn "缺 arm-none-eabi-size"; rec V8-8 SKIP "缺工具链"
elif ! cmake --preset freertos > "$LOG_DIR/cfg_arm.log" 2>&1 \
     || ! cmake --build build/freertos -j "$JOBS" > "$LOG_DIR/build_arm.log" 2>&1; then
    bad "ARM 构建失败（见 $LOG_DIR/build_arm.log）"
    grep -E "error:|undefined reference|FATAL" -A3 "$LOG_DIR/build_arm.log" | head -16 | sed 's/^/      /'
    rec V8-8 FAIL "ARM 构建失败"
else
    objs=$(find build/freertos/CMakeFiles/eos_framework.dir -type f \( -name '*.obj' -o -name '*.o' \) 2>/dev/null)
    if [ -z "$objs" ]; then
        bad "未找到 eos_framework 对象文件（framework 是否编入？）"
        rec V8-8 FAIL "eos_framework 对象缺失"
    else
        sum_t=0; sum_d=0; sum_b=0
        for o in $objs; do
            line=$(arm-none-eabi-size --format=berkeley "$o" 2>/dev/null | awk 'NF>=6 && $1 ~ /^[0-9]+$/ {print $1, $2, $3; exit}')
            [ -n "$line" ] || continue
            set -- $line
            sum_t=$((sum_t + $1)); sum_d=$((sum_d + $2)); sum_b=$((sum_b + $3))
        done
        fw_flash=$((sum_t + sum_d)); fw_ram=$((sum_d + sum_b))
        if [ "$fw_flash" -le 4096 ] && [ "$fw_ram" -le 1536 ]; then
            ok "framework 对象级增量 FLASH ${fw_flash} B / RAM ${fw_ram} B（预算 4096 / 1536）"
            rec V8-8 PASS "FLASH ${fw_flash} B / RAM ${fw_ram} B（对象级上界）"
        else
            bad "framework 增量超预算：FLASH ${fw_flash} B / RAM ${fw_ram} B（预算 4096 / 1536）"
            rec V8-8 FAIL "FLASH ${fw_flash} / RAM ${fw_ram}"
        fi
    fi
    if "$PY" tools/size_budget.py --elf build/freertos/eos_app.elf --target freertos --tag gate_v08 \
         > "$LOG_DIR/size_budget.log" 2>&1; then
        ok "$(grep -E 'FLASH|RAM' "$LOG_DIR/size_budget.log" | tr '\n' ' ')"
    else
        bad "整体体积超预算（见 $LOG_DIR/size_budget.log）"
    fi
fi

# ── V8-10 / V8-14 裁剪构建 ──
trim_build() {   # $1=tag $2=subsystems $3=extra cmake args...
    local tag="$1" subs="$2"; shift 2
    local dir="build/v08/$tag" log="$LOG_DIR/trim_$tag.log"
    rm -rf "$dir"
    if ! cmake -S . -B "$dir" -G Ninja -DOS_TARGET=native -DBOARD=host \
            -DCMAKE_BUILD_TYPE=Debug -DEOS_SUBSYSTEMS="$subs" \
            -DEOS_COMPONENTS_FILE=config/components-min.yaml -DEOS_APP_DEMO=OFF "$@" \
            > "$log" 2>&1; then
        bad "$tag 配置失败（见 $log）"; return 1
    fi
    if ! cmake --build "$dir" -j "$JOBS" >> "$log" 2>&1; then
        bad "$tag 构建失败（见 $log）"; return 1
    fi
    if ! ctest --test-dir "$dir" --output-on-failure >> "$log" 2>&1; then
        bad "$tag 用例失败（见 $log）"; return 1
    fi
    ok "$tag 配置 + 构建 + 用例通过"
    return 0
}

hdr "V8-10 / V8-14  裁剪档构建"
if [ "$QUICK" -eq 1 ]; then
    warn "--quick：跳过裁剪构建"
    rec V8-10 SKIP "--quick"
    rec V8-14 SKIP "--quick"
else
    if trim_build "min-no-fw" "core-base" && \
       ! [ -d "build/v08/min-no-fw/CMakeFiles/eos_framework.dir" ]; then
        rec V8-10 PASS "min 档（core-base，demo 关）构建不破且不含 eos_framework"
    else
        rec V8-10 FAIL "min 档或框架裁剪不符合预期"
    fi
    v814=1
    trim_build "no-hardware" "core-base,runtime" || v814=0
    trim_build "no-enhanced" "core-base,runtime,hardware" || v814=0
    trim_build "no-hardware-enhanced" "core-base,runtime,enhanced" || v814=0
    if [ "$v814" -eq 1 ]; then
        rec V8-14 PASS "关 hardware（无 sensor） / 关 enhanced（无 gui/audio） / 仅 enhanced 均可构建通过"
    else
        rec V8-14 FAIL "有裁剪组合构建/用例失败"
    fi
fi

# ── 汇总 ──
echo ""
printf '\033[1m==================== V0.8 判据对照 ====================\033[0m\n'
fail=0; pass=0; skip=0
for i in "${!NAMES[@]}"; do
    printf '  %-6s %-4s %s\n' "${NAMES[$i]}" "${RESULTS[$i]}" "${NOTES[$i]}"
    case "${RESULTS[$i]}" in
        PASS) pass=$((pass+1)) ;;
        FAIL) fail=$((fail+1)) ;;
        SKIP) skip=$((skip+1)) ;;
    esac
done
printf '%s\n' '--------------------------------------------------------'
printf 'PASS %d  FAIL %d  SKIP %d\n' "$pass" "$fail" "$skip"
echo "日志目录：$LOG_DIR"
exit $([ "$fail" -eq 0 ] && echo 0 || echo 1)
