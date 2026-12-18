#!/usr/bin/env bash
# exam.sh —— 阶段性体检（软件层全身体检）
#
# 与 tools/check_all.sh 的分工：
#   check_all.sh  每次提交都跑，6 步、120 s 内，只管"有没有破坏现有行为"
#   exam.sh       阶段性跑（版本收口、上板前、大改动后），15–30 分钟，
#                 管"这套东西到底有多结实"：压力、泄漏、随机掉电、覆盖率、长稳
#
# 体检项目（P0–P8）：
#   P0 环境快照        编译器/CMake/内核/git 状态，写进报告（结论要能复现）
#   P1 静态检查        check_deps + 组件选配闭包
#   P2 功能回归        native + ctest（全部 20+ 目标）
#   P3 内存安全        native-asan + ctest（ASan/UBSan 零报告）
#   P4 覆盖率          native-cov + gcovr（只统计，不设门禁；0 个文件判 WARN）
#   P5 压力体检        exam_osal / exam_persist / exam_net
#   P6 压力 + ASan     同一批体检用例在 ASan 下再跑一遍
#   P7 长稳            soak N 秒，采样 RSS，判"内存是否单调增长"
#   P8 资源            ARM ELF 对 96 KB 软上限判定；native 仅记录趋势
#
# 用法：
#   bash tools/exam.sh                 # 全量（含 60 s soak）
#   bash tools/exam.sh --quick         # 跳过覆盖率和长稳（约 3 分钟）
#   bash tools/exam.sh --soak 300      # 指定长稳秒数
#   bash tools/exam.sh --selftest      # 只跑判定器自检（反例必须报红）
#   bash tools/exam.sh --cron          # 只打印 crontab 行（每周一次），不跑体检
#
# 退出码：0 = 无 FAIL（SKIP/WARN 不算失败）；1 = 有 FAIL；2 = 参数错误。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

QUICK=0
SOAK_SEC=60
SELFTEST=0
CRON=0
while [ $# -gt 0 ]; do
    case "$1" in
        --quick) QUICK=1 ;;
        --soak)  shift; SOAK_SEC=${1:-60} ;;
        --selftest) SELFTEST=1 ;;
        --cron) CRON=1 ;;
        -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
        *) echo "未知参数：$1（可用：--quick | --soak <秒> | --selftest | --cron）" >&2; exit 2 ;;
    esac
    shift
done

# --cron：只打印 crontab 行，不跑体检。安装与否由人决定，脚本不替人写 crontab。
if [ "$CRON" = "1" ]; then
    cat <<EOF
# 阶段性体检（V0.3 W3）：每周一 03:00 跑一次，报告落 build/exam/<时间戳>/report.md
# 装法：crontab -e，粘下面这行（把路径换成你的实际仓库路径）
0 3 * * 1 cd $ROOT && bash tools/exam.sh >> build/exam/cron.log 2>&1
EOF
    exit 0
fi

TS=$(date +%Y%m%d-%H%M%S)
OUT="build/exam/$TS"
mkdir -p "$OUT"
PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python

# ─────────────────────────── 结果收集 ───────────────────────────

declare -a NAMES STATUS DETAILS SECS
EXAM_START=$(date +%s)

rec() { NAMES+=("$1"); STATUS+=("$2"); DETAILS+=("$3"); SECS+=("$4"); }

banner() { printf '\n\033[1m== %s ==\033[0m\n' "$1"; }

elapsed() { echo $(( $(date +%s) - $1 )); }

# ctest 汇总行，例如 "100% tests passed, 0 tests failed out of 23"
ctest_summary() { grep -E "[0-9]+% tests passed" "$1" | tail -1; }

# 失败用例名（不含序号），用于区分"santizer 报错"与"用例断言失败"：
# 前者是内存安全问题，后者是功能/压力用例自己判红灯，两者混报会误导排查。
ctest_failed_names() {
    grep -E "^[[:space:]]*[0-9]+ - .+\((Failed|Timeout|SEGFAULT|Subprocess aborted)\)" "$1" 2>/dev/null \
        | sed -E 's/^[[:space:]]*[0-9]+ - //; s/ \((Failed|Timeout|SEGFAULT|Subprocess aborted)\)$//' \
        | sort -u | tr '\n' ' ' | sed -E 's/[[:space:]]+$//'
}

# ─────────────────────── 判定器（可被 --selftest 单测）───────────────────────
#
# 为什么要抽成函数：判定逻辑写在 if 里就没法验证"它到底会不会红"。
# V0.2 的 P4 就是这么错的——0 个文件也判 PASS。抽出后 selftest 直接喂
# 反例，红不红是断言出来的，不是"看着像"。

# gcovr --print-summary 的 lines 行："lines: 85.3% (1234 out of 1447)"
cov_total() { sed -nE 's/.*lines:[^(]*\(([0-9]+) out of ([0-9]+)\).*/\2/p' "$1" 2>/dev/null | tail -1; }
cov_hit()   { sed -nE 's/.*lines:[^(]*\(([0-9]+) out of ([0-9]+)\).*/\1/p' "$1" 2>/dev/null | tail -1; }

# 输出："PASS|WARN 明细"
cov_verdict() {
    local tot hit
    tot=$(cov_total "$1")
    hit=$(cov_hit "$1")
    if [ -z "${tot:-}" ] || [ "${tot:-0}" -eq 0 ]; then
        echo "WARN 0 个文件（gcovr 未采到数据）"
        return
    fi
    echo "PASS lines ${hit}/${tot}"
}

# 输出："PASS|FAIL|WARN 明细"；$1=RAM 字节  $2=上限字节
ram_verdict() {
    local ram=$1 limit=$2
    if [ -z "${ram:-}" ] || [ -z "${limit:-}" ]; then
        echo "WARN 缺数字"
        return
    fi
    if [ "$ram" -gt "$limit" ]; then
        echo "FAIL RAM ${ram}/${limit} B（超 $((ram - limit)) B）"
    else
        echo "PASS RAM ${ram}/${limit} B（余 $((limit - ram)) B）"
    fi
}

# 从 size_budget 日志里取 RAM 数（data+bss）
ram_of_log() { sed -nE 's/^  RAM[[:space:]]+([0-9]+) B.*/\1/p' "$1" 2>/dev/null | tail -1; }

# ─────────────────────────── 自检（反例必红）───────────────────────────

selftest_run() {
    local fail=0 tmp
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT

    echo "=== exam.sh 自检：判定器必须对反例报红 ==="

    # ① 零覆盖 → WARN（V0.2 的 bug：这里曾判 PASS）
    printf 'lines: 0.0%% (0 out of 0)\nbranches: 0.0%% (0 out of 0)\n' > "$tmp/zero.txt"
    local v; v=$(cov_verdict "$tmp/zero.txt")
    if [ "${v%% *}" = "WARN" ]; then
        echo "  ✅ 零覆盖 → WARN（$v）"
    else
        echo "  ❌ 零覆盖未判 WARN（$v）"; fail=1
    fi

    # ② 有数据 → PASS
    printf 'lines: 85.3%% (1234 out of 1447)\n' > "$tmp/ok.txt"
    v=$(cov_verdict "$tmp/ok.txt")
    if [ "${v%% *}" = "PASS" ]; then
        echo "  ✅ 有覆盖数据 → PASS（$v）"
    else
        echo "  ❌ 有数据却未判 PASS（$v）"; fail=1
    fi

    # ③ 超软上限 → FAIL；恰好等于 → PASS
    v=$(ram_verdict 100000 98304)
    if [ "${v%% *}" = "FAIL" ]; then
        echo "  ✅ 超软上限 → FAIL（$v）"
    else
        echo "  ❌ 超软上限未判 FAIL（$v）"; fail=1
    fi
    v=$(ram_verdict 98304 98304)
    if [ "${v%% *}" = "PASS" ]; then
        echo "  ✅ 等于上限 → PASS（$v）"
    else
        echo "  ❌ 等于上限被误判（$v）"; fail=1
    fi

    # ④ 截断写注入必须真的生效（否则 I1 覆盖不到"扇区半写"）
    # 注意：旧二进制里可能没有 set_torn（W1 之前编的），直接跑会得假结论。
    # 所以先重建一次再验；仍失败就把实际输出打出来，别让失败原因继续藏在 /dev/null。
    local bin=build/native/tests/exam_persist_stress
    local out="$tmp/torn.out"
    if [ -d build/native ]; then
        cmake --build build/native --target exam_persist_stress -j >/dev/null 2>&1
    fi
    if [ -x "$bin" ] && "$bin" >"$out" 2>&1; then
        if grep -qE "torn_writes=[1-9]" "$out"; then
            local n; n=$(grep -oE "torn_writes=[0-9]+" "$out" | head -1)
            echo "  ✅ 截断写注入生效（$n）"
        else
            echo "  ❌ 截断写注入未生效——I1 仍只覆盖整次失败"
            grep -E "torn_writes|截断写|EXAM PASS|FAIL" "$out" | tail -4 | sed 's/^/      /'
            fail=1
        fi
    else
        echo "  ❌ $bin 不存在或运行失败（先跑一次 P2 构建）"
        [ -s "$out" ] && tail -3 "$out" | sed 's/^/      /'
        fail=1
    fi

    rm -rf "$tmp"; trap - EXIT
    if [ "$fail" -eq 0 ]; then
        echo "自检通过：判定器对该红的都红了"
        return 0
    fi
    echo "自检失败：判定器存在误判，本轮体检数字不可信" >&2
    return 1
}

if [ "$SELFTEST" = "1" ]; then
    selftest_run || exit 1
    exit 0
fi

# ─────────────────────────── P0 环境 ───────────────────────────

banner "P0 环境快照"
{
    echo "time       : $(date -Is)"
    echo "host       : $(uname -srm)"
    echo "cpu        : $(nproc) cores"
    echo "mem        : $(awk '/MemTotal/{printf "%.1f GB", $2/1048576}' /proc/meminfo 2>/dev/null || echo unknown)"
    echo "gcc        : $(gcc --version 2>/dev/null | head -1)"
    echo "cmake      : $(cmake --version 2>/dev/null | head -1)"
    echo "ninja      : $(ninja --version 2>/dev/null || echo missing)"
    echo "python     : $($PY --version 2>&1)"
    echo "git head   : $(git log --oneline -1 2>/dev/null)"
    echo "git dirty  : $(git status --porcelain 2>/dev/null | wc -l) 个改动"
    echo "gcovr      : $( (command -v gcovr || ls "$HOME/zephyrproject/.venv/bin/gcovr" 2>/dev/null) | head -1 || echo missing)"
} > "$OUT/env.txt" 2>&1
cat "$OUT/env.txt"
rec "P0 环境快照" INFO "$(grep -E '^(gcc|cmake|git head)' "$OUT/env.txt" | tr '\n' ' ')" 0

# ─────────────────────────── P1 静态检查 ───────────────────────────

banner "P1 静态检查"
T0=$(date +%s)
P1_LOG="$OUT/p1-static.log"
{
    "$PY" tools/check_deps.py
    echo "---"
    "$PY" tools/resolve_components.py --check --board "${BOARD:-host}"
} > "$P1_LOG" 2>&1
if [ $? -eq 0 ]; then
    echo "   ✅ 分层依赖 + 选配闭包通过"
    rec "P1 静态检查" PASS "$(grep -E '扫描 [0-9]+ 个文件|闭包' "$P1_LOG" | tr '\n' ' ')" "$(elapsed "$T0")"
else
    echo "   ❌ 静态检查未通过"
    tail -10 "$P1_LOG" | sed 's/^/      /'
    rec "P1 静态检查" FAIL "$(grep -E 'VIOLATION|失败' "$P1_LOG" | head -3 | tr '\n' ' ')" "$(elapsed "$T0")"
fi

# ─────────────────────────── 构建与回归的公共函数 ───────────────────────────

build_preset() {
    local preset="$1" log="$2"
    {
        cmake --preset "$preset" && cmake --build "build/$preset" -j
    } > "$log" 2>&1
}

run_ctest() {
    local dir="$1" log="$2" filter="${3:-}"
    if [ -n "$filter" ]; then
        ctest --test-dir "$dir" -R "$filter" --output-on-failure > "$log" 2>&1
    else
        ctest --test-dir "$dir" --output-on-failure > "$log" 2>&1
    fi
}

# 直接跑三个体检二进制（不走 ctest）：ctest 只在失败时回显输出，
# 而体检的价值恰恰在"通过时的指标"（续航次数、RSS、覆盖率、轮数）。
run_exam_set() {
    local dir="$1" log="$2"
    : > "$log"
    local ok=0 bad=0 detail=""
    local b
    for b in exam_osal_stress exam_persist_stress exam_net_stress; do
        local bin="$dir/tests/$b"
        if [ ! -x "$bin" ]; then
            echo "   ⏭  $b 缺失"
            detail="$detail $b=缺失"
            continue
        fi
        echo "===== $b =====" >> "$log"
        if "$bin" >> "$log" 2>&1; then
            local sum
            sum=$(awk -v pat="^EXAM PASS" '$0 ~ pat {last=$0} END{print last}' "$log")
            ok=$((ok + 1))
            echo "   ✅ $b → ${sum:-（无汇总行）}"
            detail="$detail $b=ok"
        else
            bad=$((bad + 1))
            echo "   ❌ $b 失败（见 $(basename "$log")）"
            detail="$detail $b=FAIL"
        fi
    done
    EXAM_OK=$ok; EXAM_BAD=$bad; EXAM_DETAIL=$detail
    [ "$bad" -eq 0 ]
}

# ─────────────────────────── P2 功能回归 ───────────────────────────

banner "P2 功能回归（native）"
T0=$(date +%s)
if build_preset native "$OUT/p2-build.log"; then
    if run_ctest build/native "$OUT/p2-ctest.log"; then
        echo "   ✅ $(ctest_summary "$OUT/p2-ctest.log")"
        rec "P2 功能回归" PASS "$(ctest_summary "$OUT/p2-ctest.log")" "$(elapsed "$T0")"
    else
        echo "   ❌ 有用例失败"
        grep -E "^\s*[0-9]+ - .*Failed|\*\*\*Failed|Subprocess aborted" "$OUT/p2-ctest.log" | head -10 | sed 's/^/      /'
        rec "P2 功能回归" FAIL "$(ctest_summary "$OUT/p2-ctest.log")" "$(elapsed "$T0")"
    fi
else
    echo "   ❌ 构建失败"
    grep -E "error:|Error [0-9]|ld: " -A2 "$OUT/p2-build.log" | head -20 | sed 's/^/      /'
    rec "P2 功能回归" FAIL "构建失败（见 p2-build.log）" "$(elapsed "$T0")"
fi

# ─────────────────────────── P3 内存安全 ───────────────────────────

banner "P3 内存安全（ASan/UBSan）"
T0=$(date +%s)
if build_preset native-asan "$OUT/p3-build.log"; then
    if run_ctest build/native-asan "$OUT/p3-ctest.log"; then
        echo "   ✅ $(ctest_summary "$OUT/p3-ctest.log")"
        rec "P3 ASan/UBSan" PASS "$(ctest_summary "$OUT/p3-ctest.log")" "$(elapsed "$T0")"
    else
        # 两种失败要分开说：sanitizer 报错是内存安全，用例断言失败是功能问题。
        # 之前只报"X 条报告"，用例失败时显示"0 条报告"，看着像误判。
        P3_SAN=$(grep -cE "runtime error|ERROR: AddressSanitizer" "$OUT/p3-ctest.log" || true)
        P3_BAD=$(ctest_failed_names "$OUT/p3-ctest.log")
        echo "   ❌ sanitizer ${P3_SAN:-0} 条报告；失败用例：${P3_BAD:-无}"
        grep -E "runtime error|ERROR: AddressSanitizer|SUMMARY:" "$OUT/p3-ctest.log" | head -10 | sed 's/^/      /'
        if [ "${P3_SAN:-0}" -eq 0 ] && [ -n "$P3_BAD" ]; then
            rec "P3 ASan/UBSan" FAIL "无内存报告；用例失败：${P3_BAD}" "$(elapsed "$T0")"
        else
            rec "P3 ASan/UBSan" FAIL "sanitizer ${P3_SAN:-0} 条报告；失败用例：${P3_BAD:-无}" "$(elapsed "$T0")"
        fi
    fi
else
    echo "   ❌ ASan 构建失败"
    rec "P3 ASan/UBSan" FAIL "构建失败（见 p3-build.log）" "$(elapsed "$T0")"
fi

# ─────────────────────────── P5 压力体检（先跑，P6 复用）───────────────────────────

banner "P5 压力体检（OSAL / 存储掉电 / 网络）"
T0=$(date +%s)
if [ -d build/native ]; then
    if run_exam_set build/native "$OUT/p5-exam.log"; then
        rec "P5 压力体检" PASS "$EXAM_DETAIL" "$(elapsed "$T0")"
    else
        grep -E "^\[     FAIL \]" "$OUT/p5-exam.log" | head -8 | sed 's/^/      /'
        rec "P5 压力体检" FAIL "$EXAM_DETAIL" "$(elapsed "$T0")"
    fi
else
    echo "   ⏭  跳过：native 未构建成功"
    rec "P5 压力体检" SKIP "native 未构建" 0
fi

# ─────────────────────────── P6 体检 + ASan ───────────────────────────

banner "P6 压力体检（ASan 下重跑）"
T0=$(date +%s)
if [ -d build/native-asan ]; then
    if run_exam_set build/native-asan "$OUT/p6-exam-asan.log"; then
        local_san=$(grep -cE "runtime error|AddressSanitizer" "$OUT/p6-exam-asan.log" || true)
        rec "P6 体检+ASan" PASS "$EXAM_DETAIL；sanitizer 报告 ${local_san:-0} 条" "$(elapsed "$T0")"
    else
        grep -E "runtime error|AddressSanitizer|^\[     FAIL \]" "$OUT/p6-exam-asan.log" | head -10 | sed 's/^/      /'
        rec "P6 体检+ASan" FAIL "$EXAM_DETAIL" "$(elapsed "$T0")"
    fi
else
    echo "   ⏭  跳过：native-asan 未构建成功"
    rec "P6 体检+ASan" SKIP "native-asan 未构建" 0
fi

# ─────────────────────────── P4 覆盖率 ───────────────────────────

banner "P4 覆盖率（native-cov + gcovr）"
T0=$(date +%s)
GCOVR=$(command -v gcovr 2>/dev/null || true)
[ -n "$GCOVR" ] || GCOVR=$(ls "$HOME/zephyrproject/.venv/bin/gcovr" 2>/dev/null | head -1 || true)

if [ "$QUICK" = "1" ]; then
    echo "   ⏭  --quick：跳过"
    rec "P4 覆盖率" SKIP "--quick" 0
elif [ -z "$GCOVR" ]; then
    echo "   ⏭  未找到 gcovr（pip install gcovr 或 source ~/zephyrproject/.venv/bin/activate）"
    rec "P4 覆盖率" SKIP "缺 gcovr" 0
elif build_preset native-cov "$OUT/p4-build.log"; then
    run_ctest build/native-cov "$OUT/p4-ctest.log" >/dev/null 2>&1
    # 根因（V0.3 W1 复核）：原来是在 build/native-cov 里跑 gcovr + --root/--filter。
    # gcovr 5.0 的 --filter 是相对 --root 匹配的，而 gcovr 自身只扫描**当前目录**下的
    # .gcda/.gcno；cwd 落在 build/native-cov 里，两套基准错开 → "0 out of 0"。
    # V0.1 的 tools/coverage.py 正是从仓库根跑的，所以它当时能出 79.9%。
    # 现在与 coverage.py 同一口径，并且显式排掉 third_party 与 build。
    ( cd "$ROOT" && "$GCOVR" --root "$ROOT" \
        --filter 'kernel/' --filter 'foundation/' --filter 'components/' \
        --exclude 'third_party/' --exclude 'build/' \
        --print-summary ) > "$OUT/p4-cov.txt" 2>"$OUT/p4-cov.err"

    P4V=$(cov_verdict "$OUT/p4-cov.txt")
    P4S=${P4V%% *}
    P4D=${P4V#* }

    if [ "$P4S" = "PASS" ]; then
        sed 's/^/      /' "$OUT/p4-cov.txt"
        rec "P4 覆盖率" PASS "$P4D" "$(elapsed "$T0")"
    else
        # 0 个文件不是"覆盖率低"，是"根本没测到"——这两件事必须分开说
        echo "   ⚠ $P4D"
        echo "      gcda=$(find build/native-cov -name '*.gcda' 2>/dev/null | wc -l)" \
             "gcno=$(find build/native-cov -name '*.gcno' 2>/dev/null | wc -l)" \
             "ctest=$(ctest_summary "$OUT/p4-ctest.log")"
        echo "      ctest 失败用例：$(ctest_failed_names "$OUT/p4-ctest.log" || echo 无)"
        [ -s "$OUT/p4-cov.err" ] && head -3 "$OUT/p4-cov.err" | sed 's/^/      gcovr: /'
        rec "P4 覆盖率" WARN "$P4D；gcovr 输出见 p4-cov.err" "$(elapsed "$T0")"
    fi
else
    echo "   ❌ native-cov 构建失败"
    rec "P4 覆盖率" FAIL "构建失败（见 p4-build.log）" "$(elapsed "$T0")"
fi

# ─────────────────────────── P7 长稳 ───────────────────────────

banner "P7 长稳（soak ${SOAK_SEC}s，采样 RSS）"
T0=$(date +%s)
SOAK_BIN="build/native/tests/exam_osal_stress"
if [ "$QUICK" = "1" ]; then
    echo "   ⏭  --quick：跳过"
    rec "P7 长稳" SKIP "--quick" 0
elif [ ! -x "$SOAK_BIN" ]; then
    echo "   ⏭  跳过：$SOAK_BIN 不存在"
    rec "P7 长稳" SKIP "缺可执行文件" 0
else
    "$SOAK_BIN" --soak "$SOAK_SEC" > "$OUT/p7-soak.log" 2>&1 &
    SOAK_PID=$!
    RSS_MIN=999999999; RSS_MAX=0; RSS_FIRST=0; RSS_LAST=0; SAMPLES=0
    while kill -0 "$SOAK_PID" 2>/dev/null; do
        RSS=$(awk '/VmRSS/{print $2}' "/proc/$SOAK_PID/status" 2>/dev/null)
        if [ -n "${RSS:-}" ]; then
            [ "$RSS_FIRST" = "0" ] && RSS_FIRST=$RSS
            RSS_LAST=$RSS
            [ "$RSS" -lt "$RSS_MIN" ] && RSS_MIN=$RSS
            [ "$RSS" -gt "$RSS_MAX" ] && RSS_MAX=$RSS
            SAMPLES=$((SAMPLES + 1))
        fi
        sleep 2
    done
    wait "$SOAK_PID"; SOAK_RC=$?
    GROWTH=0
    [ "$RSS_FIRST" -gt 0 ] && GROWTH=$(( (RSS_LAST - RSS_FIRST) * 100 / RSS_FIRST ))

    echo "   RSS: first=${RSS_FIRST}KB last=${RSS_LAST}KB min=${RSS_MIN}KB max=${RSS_MAX}KB 采样 ${SAMPLES} 次，增长 ${GROWTH}%"
    if [ "$SOAK_RC" -ne 0 ]; then
        echo "   ❌ soak 退出码 $SOAK_RC（队列/池未回到初值，见 p7-soak.log）"
        tail -5 "$OUT/p7-soak.log" | sed 's/^/      /'
        rec "P7 长稳" FAIL "退出码 $SOAK_RC" "$(elapsed "$T0")"
    elif [ "$GROWTH" -gt 20 ]; then
        echo "   ⚠ RSS 增长 ${GROWTH}%（未见泄漏证据但需关注）"
        rec "P7 长稳" WARN "RSS +${GROWTH}%" "$(elapsed "$T0")"
    else
        rec "P7 长稳" PASS "RSS ${RSS_FIRST}→${RSS_LAST}KB（${GROWTH}%）" "$(elapsed "$T0")"
    fi
fi

# ─────────────────────────── P8 资源 ───────────────────────────

banner "P8 资源记录"
T0=$(date +%s)

# 96 KB 软上限是 **freertos（板上）** 的预算（size_budget.py 的 BUDGET 表），
# 只有 ARM ELF 才是同口径。native ELF 含 host libc/pthread/lwIP，只能当趋势
# 与上界（07 §7.6.3）——拿它跟 96 KB 比就是量尺错配，V0.2 踩过。
ARM_ELF=build/freertos/eos_app.elf
if [ -f "$ARM_ELF" ]; then
    "$PY" tools/size_budget.py --elf "$ARM_ELF" --target freertos \
        > "$OUT/p8-arm.log" 2>&1
    ARM_RC=$?
    sed 's/^/      /' "$OUT/p8-arm.log"
    P8V=$(ram_verdict "$(ram_of_log "$OUT/p8-arm.log")" 98304)
    rec "P8 资源(ARM)" "${P8V%% *}" "${P8V#* }" "$(elapsed "$T0")"
    [ "$ARM_RC" -ne 0 ] && [ "${P8V%% *}" = "PASS" ] && \
        echo "   ⚠ size_budget 自身报了超预算（含 FLASH），详见 p8-arm.log"
else
    echo "   ⚠ 缺 $ARM_ELF：没有与 96 KB 同口径的数字"
    echo "      native 的数字只作趋势（07 §7.6.3），不参与软上限判定"
    echo "      生成：cmake --preset freertos && cmake --build build/freertos"
    rec "P8 资源(ARM)" WARN "缺 ARM ELF，软上限无法判定（V0.3 W2 会把这一步做进流程）" "$(elapsed "$T0")"
fi

# native 仍记录，便于看趋势；但**不判**软上限
if [ -x build/native/eos_app ]; then
    if "$PY" tools/size_budget.py --elf build/native/eos_app --target native \
            > "$OUT/p8-native.log" 2>&1; then
        :
    fi
    rec "P8 资源(native)" INFO "$(grep -E '^  RAM' "$OUT/p8-native.log" | tr -s ' ' | sed 's/^ *//')（仅趋势，硬上限 256 KB）" 0
else
    rec "P8 资源(native)" SKIP "缺 build/native/eos_app" 0
fi

# ─────────────────────────── P9 报告 ───────────────────────────

EXAM_SECS=$(( $(date +%s) - EXAM_START ))
PASS_N=0; FAIL_N=0; SKIP_N=0; WARN_N=0
for i in "${!STATUS[@]}"; do
    case "${STATUS[$i]}" in
        PASS) PASS_N=$((PASS_N+1)) ;;
        FAIL) FAIL_N=$((FAIL_N+1)) ;;
        SKIP) SKIP_N=$((SKIP_N+1)) ;;
        WARN) WARN_N=$((WARN_N+1)) ;;
    esac
done

REPORT="$OUT/report.md"
{
    echo "# 阶段性体检报告 · $TS"
    echo
    echo "## 结论"
    echo
    echo "- 通过 **$PASS_N** · 失败 **$FAIL_N** · 警告 **$WARN_N** · 跳过 **$SKIP_N**"
    echo "- 总耗时 **${EXAM_SECS}s**"
    echo "- 判定：$([ "$FAIL_N" -eq 0 ] && echo '**通过**（无 FAIL）' || echo '**未通过**（见下方失败项）')"
    echo
    echo "## 环境"
    echo
    echo '```'
    cat "$OUT/env.txt"
    echo '```'
    echo
    echo "## 明细"
    echo
    echo "| 阶段 | 结果 | 耗时 | 关键输出 |"
    echo "|---|---|---|---|"
    for i in "${!NAMES[@]}"; do
        echo "| ${NAMES[$i]} | ${STATUS[$i]} | ${SECS[$i]}s | ${DETAILS[$i]} |"
    done
    echo
    echo "## 日志"
    echo
    echo "全部日志在 \`$OUT\`："
    echo
    ls -1 "$OUT" | sed 's/^/- /'
    echo
    if [ "$FAIL_N" -gt 0 ]; then
        echo "## 失败项"
        echo
        for i in "${!NAMES[@]}"; do
            [ "${STATUS[$i]}" = "FAIL" ] && echo "### ${NAMES[$i]}" && echo && echo '```' && echo "${DETAILS[$i]}" && echo '```' && echo
        done
        echo "排查顺序建议：P1 静态 → P2 构建/回归 → P3 内存安全 → P5 压力；"
        echo "前一项红了，后一项的失败通常是连带结果。"
    fi
} > "$REPORT"

ln -sfn "$TS" build/exam/latest 2>/dev/null || true

printf '\n\033[1m══════════ 体检汇总 ══════════\033[0m\n'
for i in "${!NAMES[@]}"; do
    printf '%-14s %-5s %4ss  %s\n' "${NAMES[$i]}" "${STATUS[$i]}" "${SECS[$i]}" "${DETAILS[$i]}"
done
printf '══════════════════════════════\n'
echo "通过 $PASS_N · 失败 $FAIL_N · 警告 $WARN_N · 跳过 $SKIP_N，总耗时 ${EXAM_SECS}s"
echo "报告：$REPORT"

[ "$FAIL_N" -eq 0 ] && exit 0 || exit 1
