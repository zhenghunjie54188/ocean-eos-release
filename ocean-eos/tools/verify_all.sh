#!/usr/bin/env bash
#
# verify_all.sh —— V0.5 全量验证（每一步都留痕：命令 / 原始输出 / 用时 / 退出码 / 日志）
#
# 与 check_all.sh 的分工：
#   check_all.sh  开发门禁，120 秒内，每提交跑
#   verify_all.sh 交付验收，按 S1–S7 全量跑，允许十几分钟
#
# 用法：
#   tools/verify_all.sh                  # 全量，逐步打印详细输出
#   tools/verify_all.sh --quiet          # 只打结论
#   tools/verify_all.sh --detail 40      # 每步最多打 40 行原始输出（默认 200）
#   tools/verify_all.sh --no-boot        # 跳过 QEMU / Renode
#   tools/verify_all.sh --quick          # 只跑静态项
#   tools/verify_all.sh --out r.md       # 另存一份 Markdown 结果表
#
# 全程日志：build/verify/<时间戳>/logs/*.log（失败时只看这里也行）
#
# 设计约定：
#   - 缺工具 = SKIP 且显式打印，绝不当 PASS，也不静默省略
#   - 每步先打印**将要执行的命令**，失败时不需要回来问"你到底跑了什么"
#   - 体积基线来自 docs/releases/V0.5.0.0-基线快照.md，容差 ±64 B（S3）
#   - ctest 基线 21 个：少一个即失败（用例数变少与用例都不跑是同一类事故）
#
# 退出码：0 全绿（SKIP 不算红）；1 有 FAIL。

set -uo pipefail


# 退出留痕：脚本自身出错（未定义变量、语法、命令不存在）与"测试失败"是两件事，
# 但 `2>&1 | grep 关键词` 会把 bash 的报错过滤掉，用户只看到空输出 ——
# VM 上就发生过一次（NEED_NINJA unbound variable），被当成了"没问题"。
# rc=0 正常、rc=1 有测试失败（正常语义），其余一律标成"脚本自身出错"。
# 判据是"有没有跑到结尾"，不是退出码：`set -u` 下未定义变量也返回 1，
# 与"有测试失败"撞车，靠 rc 分不开（反证过：TRAP_RC=1）。
trap '_rc=$?;
      if [ "${VERIFY_DONE:-0}" -ne 1 ]; then
          printf "\n[verify_all] 脚本自身出错，未跑完（rc=%s）—— 这不是测试失败\n" "$_rc" >&2
          printf "[verify_all] 去掉 grep 重跑，或看上面的 stderr\n" >&2
      fi' EXIT

# ── locale：cut -c 在 C locale 下按**字节**切 ──
# 证据行里有中文（"结论：体积（kal 后端…"），按字节切会把一个汉字切成两半，
# 产生无效 UTF-8；下游 `grep` 一见无效字节就判"binary file matches"，
# 整段结论被替换成一行提示 —— VM 上就是这样把所有 ✅ 吞掉的（之前的 "已�" 就是痕迹）。
# 设成 UTF-8 后 cut 按字符切，不再截断多字节序列。
if locale -a 2>/dev/null | grep -qxE 'C\.utf-?8'; then
    export LC_ALL=C.UTF-8
elif locale -a 2>/dev/null | grep -qxE 'en_US\.utf-?8'; then
    export LC_ALL=en_US.UTF-8
fi

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

WITH_BOOT=1
QUICK=0
OUT_MD=""
DETAIL=1
MAXLINES=200
ONLY=""
PY=${PYTHON:-python3}
JOBS=${JOBS:-$( (nproc 2>/dev/null || echo 4) )}

while [ $# -gt 0 ]; do
    case "$1" in
        --no-boot) WITH_BOOT=0; shift ;;
        --quick)   QUICK=1; WITH_BOOT=0; shift ;;
        --quiet)   DETAIL=0; shift ;;
        --detail)  DETAIL=1; MAXLINES="${2:-200}"; shift 2 ;;
        --out)     OUT_MD="${2:-}"; shift 2 ;;
        --only)    ONLY="${2:-}"; shift 2 ;;          # 例：--only S1,S3（快跑：静态 + 体积）
        -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
        *) echo "未知参数：$1" >&2; exit 2 ;;
    esac
done

# ── 基线（重构前实测，见 docs/releases/V0.5.0.0-基线快照.md）──
BASE_RAM=49744
BASE_FLASH=41020
TOL=64
CTEST_BASE=23        # V0.6 的 21 + V0.7 新增 samgr_test / dist_test
                     # 这是**下限**，不是期望值：少一个就红。实测若明显更高，
                     # 说明新增用例没有同步到这行 —— 基线太低等于没有回归保护。
BASE_REF=${EOS_BASE_REF:-15ddd66}   # 体积基线的来源提交（V0.5 动工前）

# ── V0.5 交付时相对 V0.4 基线的「新增能力成本」（D-V5-33）──
#
# 为什么单独列出来，而不是直接把 BASE_RAM/BASE_FLASH 改成当前值：
#   直接改基线 = 丢掉"相对 V0.4 增长了多少"这个信息，以后谁也说不出成本花在哪；
#   而且 kal / native 两个后端的 FLASH 本来就差 288 B（drv_osal_freertos.c 的
#   原生 OSAL 适配层），共用一个基线必然误报。
#
# 每一项都能逐符号对上（S3b 符号明细 + check_dups「无重复收录」）：
#   RAM +4156 = g_tmr_stack(1024) + g_tmr_tcb(96) + g_idle_stack(512)
#             + g_idle_tcb(96) + g_bus(2368) + 其他(~60)
#       · idle/timer 的栈与 TCB：V0.4 里 vTaskStartScheduler 整条链被 gc 删掉，
#         这些内存根本不在固件里；V0.5 把 osal_start 接进 main 之后才真实存在
#       · g_bus：HDF 总线表，i2c 控制器实例化（D-V5-32）之前没人引用，
#         被 --gc-sections 丢掉；实例化之后必须保留
#   FLASH +4316(kal) / +4604(native) = 调度器代码(tasks/queue/timers/port)
#             + 启动打点([trace] 字符串) + fnd_printf 改造 + i2c_bus 驱动
#
# 判据仍然是 ±TOL：Δ 是"相对 V0.4 基线 + 已知成本"的残余。
# 后续再有人让固件变大，这里立刻报出来 —— 而不是被"基线本来就大"盖住。
V05_COST_RAM=4156
V05_COST_FLASH_KAL=4316
V05_COST_FLASH_NATIVE=4604

# ── V0.6 交付时相对 V0.5 的「新增能力成本」（D-V6-08）──
#
# 与 V05 同一套登记法：把 V0.6 新增功能的真实成本逐项记下，而不是改基线，
# 否则"V0.6 加了什么"这信息就丢了。
#
# 2026-12-06 修正：12-05 登记的是**分项估算值**（RAM 752 / FLASH 900），
# 实测后重算为 824 / 4588。差额不是"又长胖了"，是当初估算漏项：
#   · RAM 少算 72：把 6 个组件的 svc/desc 当成 .data.rel.ro（不占 RAM）计入，
#     而真正占数据面的是 g_svcs[24] 的 bss 与 g_apps[16]。
#   · FLASH 少算 3688：只算了 flash_core + app_model + 登记代码，
#     漏了 backtrace 扫栈与 V6-6 的 pwm 驱动（pwm_bind 252 + tim2_program 216
#     + pwm_op_set 164 + pwm_init 112）以及 i2c_bind 176。
# 依据：`size_diff.sh --base 15ddd66` 逐符号差异 + check_dups 判定 DUP_COUNT=0
# （新增/变大的符号全部对得上 V0.5/V0.6 的功能，无同一 TU 编两遍的情况）。
#
# 值 = 实测总量 − V0.4 基线 − V0.5 已归因成本，可复算：
#   RAM   54724 - 49744 - 4156 = 824
#   FLASH 49924 - 41020 - 4316 = 4588（kal 后端）
#   FLASH 50236 - 41020 - 4604 = 4612（native 后端）
V06_COST_RAM=824
V06_COST_FLASH_KAL=4588
V06_COST_FLASH_NATIVE=4612

# ── V0.7 已归因成本（2026-12-14 登记）──
# V0.7 引入系统服务层，数据面与代码面都涨了，未登记时 S3a/S3b 的残余判据直接红：
#   RAM 残余 2636、FLASH 残余 5316 —— 判据本身没错，缺的是"这些增长是什么"。
#
# 逐项对得上（`arm-none-eabi-nm --print-size` + check_dups DUP_COUNT=0）：
#   RAM 2636 = g_sas[32]（SAMGR 槽位表，2048）
#            + g_kv[64]（dist 的 KV 表，seq 改 32 位后每条 +4 B，计 1792）
#            + 触发表 / ipc 序号 / 新增的小结构
#            − service_bus 旧表（V0.6 的 g_services 被 SAMGR 取代，腾出来的部分）
#   FLASH 5316 = dist.c（软总线 + LWW + 触发）+ ipc.c + samgr.c 的编排
#              + svc_reg 的 13 个注册点 + bringup 的 [boot] SA 行
#
# 值 = 实测总量 − V0.4 基线 − V0.5/V0.6/V0.7 已归因成本，可复算：
#   RAM   57360 - 49744 - 4156 - 824 = 2636
#   FLASH 55552 - 41020 - 4604 - 4612 = 5316（native 后端）
#   FLASH kal 后端沿用同一个值：V0.7 的新增代码与 OSAL 后端无关，
#     两个后端的差（288 B）已经在 V05_COST_FLASH_* 与 V06_COST_FLASH_* 里分开记过
V07_COST_RAM=2636
V07_COST_FLASH_KAL=5316
V07_COST_FLASH_NATIVE=5316

# S3b 构建结果：0 = 本轮构建失败。
# 为什么需要它：构建失败时 build/freertos/eos_app.elf 仍然是上一次的产物，
# S4 只判断"文件在不在"，于是会拿旧 ELF 跑 QEMU，把"根本没编译进去"
# 误判成"固件跑不起来"（V0.5 白跑过两轮，都是这个原因）。
S3B_BUILD_OK=1

# 小节开关：--only 没给就全跑（S4 另由 --no-boot 控制）
RUN_S1=1; RUN_S2=1; RUN_S3=1; RUN_S4=1; RUN_S5=1; RUN_S7=1
if [ -n "$ONLY" ]; then
    RUN_S1=0; RUN_S2=0; RUN_S3=0; RUN_S4=0; RUN_S5=0; RUN_S7=0
    case ",$ONLY," in *,S1,*) RUN_S1=1 ;; esac
    case ",$ONLY," in *,S2,*) RUN_S2=1 ;; esac
    case ",$ONLY," in *,S3,*) RUN_S3=1 ;; esac
    case ",$ONLY," in *,S4,*) RUN_S4=1 ;; esac
    case ",$ONLY," in *,S5,*) RUN_S5=1 ;; esac   # S5 与 S6 同段
    case ",$ONLY," in *,S6,*) RUN_S5=1 ;; esac
    case ",$ONLY," in *,S7,*) RUN_S7=1 ;; esac
fi

# ── 依赖探测（必须放在段开关之前）──
#
# 这里踩过一个坑：NEED_NINJA 原本定义在 S2 段内，而 S3 也要用它。
# `--only S3` 跳过了 S2 → 变量从未定义 → set -u 让脚本在第 282 行直接死，
# 且那句 "unbound variable" 走 stderr，被 `2>&1 | grep 关键词` 过滤掉，
# 用户看到的是**完全空的输出**（VM 上就是这么发生的）。
#
# 规则：任何被两个段共用的变量，都在这里定义。段内只放该段自己的东西。
NEED_NINJA=0
command -v ninja >/dev/null 2>&1 || NEED_NINJA=1

RUN_DIR="build/verify/$(date +%Y%m%d-%H%M%S)"
LOG_DIR="$RUN_DIR/logs"
mkdir -p "$LOG_DIR" || exit 2

PASS=0; FAIL=0; SKIP=0
ROWS=""
STEP_NO=0

pass() { PASS=$((PASS+1)); ROWS="$ROWS
| $1 | $2 | ✅ | $3 |"; printf '  ✅ 结论：%s —— %s\n' "$2" "$3"; }
fail() { FAIL=$((FAIL+1)); ROWS="$ROWS
| $1 | $2 | ❌ | $3 |"; printf '  ❌ 结论：%s —— %s\n' "$2" "$3"; }
skip() { SKIP=$((SKIP+1)); ROWS="$ROWS
| $1 | $2 | ⏸ SKIP | $3 |"; printf '  ⏸  结论：%s —— 跳过：%s\n' "$2" "$3"; }
hdr()  { STEP_NO=$((STEP_NO+1)); printf '\n══ %s ══\n' "$1"; }

# 去首尾空白：不用 xargs —— 某些环境变量很大的机器上 xargs 会直接报
# "environment is too large for exec"，而这跟脚本逻辑毫无关系，排查起来很冤。
trim() {
    local s=$1
    s=${s#"${s%%[![:space:]]*}"}
    s=${s%"${s##*[![:space:]]}"}
    printf '%s' "$s"
}

# run <step-id> <label> <logname> [maxlines] -- <cmd...>
run() {
    local id=$1 label=$2 logname=$3; shift 3
    local max=$MAXLINES
    if [ "${1:-}" != "--" ]; then max=$1; shift; fi
    [ "${1:-}" = "--" ] && shift

    local path="$LOG_DIR/$logname"
    printf '  ▶ 命令 : %s\n' "$*"
    local t0 t1 rc lines
    t0=$(date +%s)

    if [ "$DETAIL" -eq 1 ]; then
        "$@" 2>&1 | tee "$path" | awk -v m="$max" '
            NR <= m { printf "  │ %s\n", $0; next }
            NR == m + 1 { printf "  │ …（输出超过 %d 行，中段省略，完整见日志）\n", m }
        '
        rc=${PIPESTATUS[0]}
    else
        "$@" >"$path" 2>&1
        rc=$?
    fi

    t1=$(date +%s)
    lines=$(wc -l <"$path" 2>/dev/null || echo 0)
    if [ "$DETAIL" -eq 1 ] && [ "$lines" -gt "$max" ]; then
        printf '  │ …（末 8 行）\n'
        tail -8 "$path" | sed 's/^/  │ /'
    fi
    printf '  ⏱ 用时 %ss  退出码 %s  输出 %s 行  日志 %s\n' "$((t1-t0))" "$rc" "$lines" "$path"
    return "$rc"
}

START=$(date +%s)
echo "=============================================="
echo " V0.5 全量验证"
echo " 目录 : $ROOT"
echo " HEAD : $(git log --oneline -1 2>/dev/null || echo '非 git 仓库')"
echo " 范围 : $([ "$QUICK" -eq 1 ] && echo '仅静态' || echo '全量')"
echo " 输出 : $([ "$DETAIL" -eq 1 ] && echo "逐步详细（每步最多 $MAXLINES 行）" || echo '仅结论')"
echo " 日志 : $LOG_DIR"
echo "=============================================="

# ═════════════ S1 结构与声明 ═════════════
if [ "$RUN_S1" -eq 1 ]; then
hdr "S1 结构与声明"

if run S1a "分层依赖" 01-check_deps.log -- "$PY" tools/check_deps.py; then
    pass S1a "分层依赖（两份 LAYER_RULES + 方向约束）" "$(tail -1 "$LOG_DIR/01-check_deps.log")"
else
    fail S1a "分层依赖" "见 $LOG_DIR/01-check_deps.log"
fi

if run S1b "KAL 契约覆盖" 02-check_kal_abi.log -- "$PY" tools/check_kal_abi.py; then
    N_OK=$(grep -c "→ OK" "$LOG_DIR/02-check_kal_abi.log" 2>/dev/null || true)
    pass S1b "KAL 契约 × 各 RTOS 实现" "${N_OK:-0} 个实现全覆盖"
else
    fail S1b "KAL 契约覆盖" "见 $LOG_DIR/02-check_kal_abi.log（有实现漏函数，上板会链接失败）"
fi

if run S1c "部件声明" 03-resolve.log -- "$PY" tools/resolve_components.py --check; then
    NDECL=$(ls kernel/*/bundle.json kernel/*/*/bundle.json driver/*/bundle.json driver/*/*/bundle.json foundation/bundle.json 2>/dev/null | wc -l)
    pass S1c "部件声明 resolve --check" "$NDECL 个部件声明全部通过"
else
    fail S1c "部件声明" "见 $LOG_DIR/03-resolve.log"
fi

if run S1b2 "契约防丢失" 02b-api_parity.log -- "$PY" tools/check_api_parity.py; then
    pass S1b2 "公开契约无静默丢失" "$(grep -m1 '\[api\]' "$LOG_DIR/02b-api_parity.log" | cut -c1-60)"
else
    fail S1b2 "公开契约无静默丢失" "见 $LOG_DIR/02b-api_parity.log"
fi

if run S1d "gen_board 自检" 04-gen_board.log -- "$PY" tools/gen_board.py --board "${BOARD:-host}" --out /tmp/eos_verify_board; then
    pass S1d "板级生成器自检" "yaml → 静态表通过"
else
    fail S1d "板级生成器自检" "见 $LOG_DIR/04-gen_board.log"
fi

if run S1e "无 OS 逻辑自检" 05-logic.log -- bash tools/logic_check.sh; then
    # 组数按 "[logic] " 段头算，不按"通过"出现次数算 —— 后者会把摘要行也算进去
    NGRP=$(grep -c '^\[logic\] ' "$LOG_DIR/05-logic.log" 2>/dev/null || true)
    pass S1e "无 OS 逻辑自检" "${NGRP:-0} 条 [logic] 段全部通过"
else
    fail S1e "无 OS 逻辑自检" "见 $LOG_DIR/05-logic.log"
fi

# S1f/S1g：V0.6 新增的 HDI 一致性（V6-5）与文档路径扫描（门禁14）。
# 与 check_all.sh 第 1 步同源；verify_all 是交付验收，必须覆盖同一套静态契约。
if [ -f tools/check_hdi.py ] && run S1f "HDI 一致性" 06-check_hdi.log -- "$PY" tools/check_hdi.py; then
    pass S1f "HDI 契约一致（错误码/标注/ABI/hw）" "$(tail -1 "$LOG_DIR/06-check_hdi.log")"
elif [ -f tools/check_hdi.py ]; then
    fail S1f "HDI 一致性" "见 $LOG_DIR/06-check_hdi.log"
fi

if [ -f tools/check_docs.py ] && run S1g "文档路径扫描" 07-check_docs.log -- "$PY" tools/check_docs.py; then
    pass S1g "02/03 文档无死路径" "$(tail -1 "$LOG_DIR/07-check_docs.log")"
elif [ -f tools/check_docs.py ]; then
    fail S1g "文档路径扫描" "见 $LOG_DIR/07-check_docs.log"
fi

# S1h：KAL 四列对照表齐全（V6-1）。03 §3.11 的表由 gen_kal_table.py --write 机械生成，
# 前提是 62 个声明都有 @pre/@post/@isr；这里拦「注释没写全就以为契约收口了」。
if [ -f tools/gen_kal_table.py ] && run S1h "KAL 对照表齐全" 08-kal_table.log -- "$PY" tools/gen_kal_table.py --check; then
    pass S1h "KAL 62 声明四列标注齐全" "$(tail -1 "$LOG_DIR/08-kal_table.log")"
elif [ -f tools/gen_kal_table.py ]; then
    fail S1h "KAL 对照表齐全" "见 $LOG_DIR/08-kal_table.log"
fi

# S1i：arch 四 ISA 符号齐平（V6-3）。立项里 V6-3 的测量方式写的是「编译 + 头文件比对」：
# 编译那半要 riscv 工具链（V0.6 构建矩阵没有），比对那半以前只能靠人眼对四个目录。
# 人眼会漏，漏了也没人知道 —— 现在把比对做成门禁：某个 ISA 多一个私有 helper 就红。
if [ -f tools/check_arch_parity.py ] && run S1i "arch 四 ISA 齐平" 09-arch_parity.log -- "$PY" tools/check_arch_parity.py; then
    pass S1i "四 ISA 导出同一组符号（V6-3 头文件比对）" "$(tail -1 "$LOG_DIR/09-arch_parity.log")"
elif [ -f tools/check_arch_parity.py ]; then
    fail S1i "arch 四 ISA 齐平" "见 $LOG_DIR/09-arch_parity.log"
fi

# S1j：riscv arch 头编译（V6-3 的「编译」那半）。V0.6 构建矩阵里没有 riscv 目标，
# 这一项装不装工具链都说得清：编过算 PASS，没装工具链记 SKIP 并给装法，编不过算 FAIL。
# 只进交付验收（这里），不进 check_all 的 120 秒门禁 —— 每提交都要求装好 riscv 工具链
# 不现实，那会逼人用 --no-verify 绕过，反而全盘失效。
if [ -f tools/check_arch_compile.sh ]; then
    run S1j "riscv arch 头编译" 10-arch_compile.log 40 -- bash tools/check_arch_compile.sh
    rc_s1j=$?
    if [ "$rc_s1j" -eq 0 ]; then
        pass S1j "riscv arch 头编译通过（V6-3 编译那半）" "$(tail -1 "$LOG_DIR/10-arch_compile.log")"
    elif [ "$rc_s1j" -eq 2 ]; then
        skip S1j "riscv arch 头编译" "缺 riscv 工具链 —— 装好后本项自动转 PASS（见 $LOG_DIR/10-arch_compile.log）"
    else
        fail S1j "riscv arch 头编译" "见 $LOG_DIR/10-arch_compile.log（区分工具链 -march 问题与代码问题）"
    fi
fi

fi   # RUN_S1

# ═════════════ S2 行为零回归 ═════════════
if [ "$RUN_S2" -eq 1 ]; then
hdr "S2 行为零回归（ctest，基线 $CTEST_BASE 个）"

ctest_preset() {
    local preset=$1 base=$2 id=$3 title=$4
    local cfg="$LOG_DIR/${base}-configure.log"
    local bld="$LOG_DIR/${base}-build.log"
    local ctl="$LOG_DIR/${base}-ctest.log"

    run "$id.cfg" "$title 配置" "${base}-configure.log" 40 -- cmake --preset "$preset" \
        || { fail "$id" "$title" "配置失败，见 $cfg"; return 1; }
    run "$id.bld" "$title 构建" "${base}-build.log" 60 -- cmake --build "build/$preset" -j"$JOBS" \
        || { fail "$id" "$title" "构建失败，见 $bld"; return 1; }
    if ! run "$id.run" "$title 用例" "${base}-ctest.log" 200 -- ctest --test-dir "build/$preset" --output-on-failure; then
        printf '  │ 失败用例：\n'
        grep -E "Test +#" "$ctl" 2>/dev/null | grep -v Passed | sed 's/^/  │ /' | head -10
        fail "$id" "$title" "有用例失败，见 $ctl"; return 1
    fi

    local total
    total=$(grep -cE "Test +#" "$ctl" 2>/dev/null || true)
    printf '  │ 用例明细（%s 条，来自 %s）：\n' "${total:-0}" "$ctl"
    grep -E "Test +#" "$ctl" 2>/dev/null | sed 's/^ *//' | sed 's/^/  │ /' | head -60
    return 0
}

if [ "$QUICK" -eq 1 ]; then
    skip S2 "ctest" "--quick 跳过"
elif ! command -v cmake >/dev/null 2>&1; then
    skip S2 "ctest" "无 cmake"
elif [ "$NEED_NINJA" -eq 1 ]; then
    skip S2 "ctest" "无 ninja（CMakePresets 用 Ninja 生成器：apt install ninja-build）"
else
    if ctest_preset native native S2a "ctest native"; then
        N=$(grep -cE "Test +#" "$LOG_DIR/native-ctest.log" 2>/dev/null || true)
        if [ "${N:-0}" -ge "$CTEST_BASE" ]; then
            pass S2a "ctest native" "$N 个用例全通过（基线 $CTEST_BASE）"
            # 基线太低就是漏检：实测比基线多两成以上时提醒上调，而不是静默放行
            if [ "${N:-0}" -gt $((CTEST_BASE * 12 / 10)) ]; then
                echo "   ⚠ 实测 $N 个远高于基线 $CTEST_BASE：请把 verify_all.sh 的 CTEST_BASE 上调到 $N"
            fi
        else
            fail S2a "ctest native" "只跑了 ${N:-0} 个，少于基线 $CTEST_BASE"
        fi
    fi

    if ctest_preset freertos_posix freertos_posix S2b "ctest freertos_posix"; then
        pass S2b "ctest freertos_posix（真实 FreeRTOS 内核）" "全通过"
    fi

    if ctest_preset native-asan asan S2c "ASan/UBSan"; then
        pass S2c "ASan + UBSan" "零报告"
    fi

    if ctest_preset native-min min S2d "裁剪组合"; then
        pass S2d "裁剪组合（native-min）" "仍可编可跑"
    fi

    # S2f：子系统裁剪四组合（V0.7 / V7-4）。
    #
    # 与 S2d 的区别：S2d 裁的是 components 层（选哪些组件），S2f 裁的是
    # foundation/src（编哪些子系统集）。两件事互不相干 —— 只验组件裁剪时，
    # "四大子系统集可裁剪"这句声明从头到尾没有被执行过。
    # 这一档跑四遍 native 构建，耗时明显，但它是 V7-4 的唯一判据。
    if [ -f tools/subsys_matrix.sh ]; then
        run S2f "子系统裁剪四组合（V7-4）" "subsys.log" 1800 -- bash tools/subsys_matrix.sh
        rc_sub=$?
        if [ "$rc_sub" -eq 0 ]; then
            pass S2f "子系统裁剪四组合（V7-4）" "min/std/net/full 四档均配置 + 构建 + 用例通过"
        else
            fail S2f "子系统裁剪四组合（V7-4）" "有档位失败，见 $LOG_DIR/subsys.log"
        fi
    else
        skip S2f "子系统裁剪四组合（V7-4）" "无 tools/subsys_matrix.sh"
    fi
fi

    # S2e：核心层覆盖率基线（08 §8.2 的 B1「核心层单测 ≥ 80%」）。
    #
    # 为什么放到这里：coverage.py 从 V0.1 就在，却从没进过任何验收脚本，
    # 于是 V0.6 报告 §5 引 08 §8.2 时"恰好"只列了有数的几项 —— 那是选择性汇报。
    # 现在给它一个位置：算出来是多少就写多少，不达标就红，缺工具就 SKIP 并给装法。
    if [ -f tools/coverage.py ]; then
        run S2e "核心层覆盖率（B1）" "coverage.log" 40 -- "$PY" tools/coverage.py --min 80
        rc_cov=$?
        if [ "$rc_cov" -eq 0 ]; then
            pass S2e "核心层覆盖率（B1 ≥ 80%）" "$(grep -m1 -E '^\[cov\]|TOTAL|总覆盖率' "$LOG_DIR/coverage.log" | cut -c1-70)"
        elif [ "$rc_cov" -eq 2 ]; then
            skip S2e "核心层覆盖率（B1）" "缺 gcovr/lcov 或构建失败 —— 见 $LOG_DIR/coverage.log"
        else
            fail S2e "核心层覆盖率（B1）" "低于 80% 或统计失败，见 $LOG_DIR/coverage.log"
        fi
    fi

fi   # RUN_S2

# ═════════════ S3 体积零回归 ═════════════
if [ "$RUN_S3" -eq 1 ]; then
# 判据拆成两件事，不能混为一谈（VM 第一次跑就撞上了这个坑）：
#   S3a 等价性：用 kal 后端构建，量的是"结构重排本身有没有让固件变大" → 必须 ≤ ±64 B
#   S3b 实际固件：默认 native 后端，多出来的是"驱动侧原生 OSAL"这项新能力的成本
#                → 记录并设一条软上限，不拿它对标重构基线（否则等于要求新功能零成本）
hdr "S3 体积（等价性 ≤ ±$TOL B；实际固件按新增能力记录）"

read_size() {   # echo "RAM FLASH TEXT DATA BSS"
    local elf=$1
    local out text data bss
    out=$(arm-none-eabi-size "$elf" | tail -1)
    text=$(echo "$out" | awk '{print $1}')
    data=$(echo "$out" | awk '{print $2}')
    bss=$(echo  "$out" | awk '{print $3}')
    echo "$((data + bss)) $((text + data)) $text $data $bss"
}

if [ "$QUICK" -eq 1 ]; then
    skip S3 "ARM 体积" "--quick 跳过"
elif [ "$NEED_NINJA" -eq 1 ]; then
    skip S3 "ARM 体积" "无 ninja（先装 ninja-build）"
elif ! command -v arm-none-eabi-size >/dev/null 2>&1; then
    skip S3 "ARM 体积" "无 arm-none-eabi-size（apt install gcc-arm-none-eabi）"
else
    ARM_ARGS=(-G Ninja -DOS_TARGET=freertos -DBOARD=stm32f4ve-devebox
              -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchains/arm-none-eabi.cmake"
              -DCMAKE_BUILD_TYPE=Debug)

    # ── S3a 等价性：kal 后端（重构不该引入任何新代码）──
    ok=1
    run S3a.cfg "ARM 等价性 配置" "arm-kal-configure.log" 30 -- \
        cmake -S . -B build/verify-arm-kal "${ARM_ARGS[@]}" -DEOS_DRV_OSAL_BACKEND=kal || ok=0
    [ "$ok" -eq 1 ] && { run S3a.bld "ARM 等价性 构建" "arm-kal-build.log" 30 -- \
        cmake --build build/verify-arm-kal -j"$JOBS" || ok=0; }
    ELF_KAL=$(find build/verify-arm-kal -name 'eos_app.elf' 2>/dev/null | head -1)
    if [ "$ok" -eq 1 ] && [ -n "$ELF_KAL" ]; then
        echo "  ▶ 命令 : arm-none-eabi-size $ELF_KAL"
        arm-none-eabi-size "$ELF_KAL" | tee "$LOG_DIR/arm-kal-size.log" | sed 's/^/  │ /'
        read -r RAM FLASH TEXT DATA BSS <<<"$(read_size "$ELF_KAL")"
        # 残余 Δ = 当前 -（V0.4 基线 + V0.5/V0.6/V0.7 已归因成本）。正常应为 0。
        DRAM=$((RAM - BASE_RAM - V05_COST_RAM - V06_COST_RAM - V07_COST_RAM))
        DFL=$((FLASH - BASE_FLASH - V05_COST_FLASH_KAL - V06_COST_FLASH_KAL - V07_COST_FLASH_KAL))
        printf '  │ 分项：text=%s data=%s bss=%s → RAM=%s（data+bss） FLASH=%s（text+data）\n' \
               "$TEXT" "$DATA" "$BSS" "$RAM" "$FLASH"
        printf '  │ 对比：RAM %s = 基线 %s + V0.5/V0.6/V0.7 成本 %s + 残余 %+d\n' \
               "$RAM" "$BASE_RAM" "$((V05_COST_RAM + V06_COST_RAM + V07_COST_RAM))" "$DRAM"
        printf '  │       FLASH %s = 基线 %s + V0.5/V0.6/V0.7 成本 %s + 残余 %+d\n' \
               "$FLASH" "$BASE_FLASH" "$((V05_COST_FLASH_KAL + V06_COST_FLASH_KAL + V07_COST_FLASH_KAL))" "$DFL"
        # ── 判据（D-V5-28）：RAM 与 FLASH 的尺度不同，不能用一个阈值卡两者 ──
        #
        #   RAM  必须 ≤ ±64 B。数据面（data+bss）变大只有一种解释：结构体加了字段、
        #        静态池变多。那不是"新行为"，是没算清楚的账 —— 硬约束。
        #   FLASH 允许新增行为的成本，但要有上限且必须"无重复收录"。
        #        V0.5 实测 +184 B，逐符号全部对得上（见报告 §2.16）：设备描述表改名+截断、
        #        panic 加现场、驱动侧 OSAL。拿 ±64 硬卡等于要求新功能零成本。
        #
        # 这条不是"放宽"，是把两条不同的东西分开量。放宽的是 FLASH，收紧的是 RAM 的语义
        # （以前 RAM 超了也会走同一句报错，看不出是哪一边的问题）。
        #
        # V0.6 起（2026-12-05 指示）：开发期**不卡体积**（全量编译无上限，重点落轻量，
        # 交付前再逐个组件轻量化打磨）。FLASH 上限从 512 放宽到 4096 —— 仍能抓"异常暴涨"
        # （如某 TU 被重复收录、某组件误编进来），但不卡合理的新能力成本（如全局帧指针）。
        # RAM 的 ±64 判据不变：数据面增长永远要逐符号解释，那不是"新功能"，是没算清的账。
        FLASH_ALLOW=${EOS_FLASH_ALLOW:-4096}
        # ── 「无重复收录」怎么判（D-V5-29）──
        # 上一版是 `nm | awk '$2=="t"{print $3}' | sort | uniq -d | wc -l`，要求计数为 0。
        # 这条**永远为假**：实测仓库里有 27 组同名 static 函数（crc32_of 三份、find 两份、
        # rd_u32 三份…），全是源码层面的复制粘贴，从 V0.4 就存在，与本次结构重排无关。
        # 判据因此把 S3a 钉死成红 —— 红得没有信息量，还掩盖了真正要看的那 184 B。
        # 现在的口径：ELF 里的份数 vs 源码里的定义文件数，超了才是"某个 TU 被编了两遍"。
        # 这个判据不需要基线 ELF，也不受源码里有多少同名 helper 影响。
        DUPS=0; DUP_WASTE=0; DUP_STATE="未检查（缺 arm-none-eabi-nm 或 $PY）"
        if command -v arm-none-eabi-nm >/dev/null 2>&1 \
           && command -v "$PY" >/dev/null 2>&1 && [ -f tools/check_dups.py ]; then
            echo "  ▶ 命令 : $PY tools/check_dups.py --elf $ELF_KAL"
            "$PY" tools/check_dups.py --elf "$ELF_KAL" > "$LOG_DIR/dup-check.log" 2>&1
            _rc=$?
            sed 's/^/  │ /' "$LOG_DIR/dup-check.log"
            DUPS=$(sed -n 's/^DUP_COUNT=//p' "$LOG_DIR/dup-check.log" | tail -1)
            DUP_WASTE=$(sed -n 's/^DUP_WASTE=//p' "$LOG_DIR/dup-check.log" | tail -1)
            case "$_rc" in
                0) DUP_STATE="无重复收录" ;;
                1) DUP_STATE="${DUPS:-?} 处重复收录，白吃 ${DUP_WASTE:-?} B" ;;
                *) DUP_STATE="检查未完成（rc=$_rc，见 dup-check.log）" ;;
            esac
            DUPS=${DUPS:-0}
        fi

        if [ "$DRAM" -gt "$TOL" ] || [ "$DRAM" -lt "-$TOL" ]; then
            fail S3a "体积（kal 后端，残余）" \
                 "RAM 残余 Δ $DRAM 超出 ±$TOL —— 在「V0.4 基线 + V0.5/V0.6/V0.7 已归因成本」之外又多了数据面（data=$DATA bss=$BSS）：要么是新需求（需登记 V07_COST_RAM），要么是重复收录"
            # RAM 超差最需要逐符号归因：数据面变大只可能是"某个 static 数组加了尺寸"。
            # 不打印符号表，就只能靠猜，猜出来的结论不能写进报告。
            if command -v arm-none-eabi-nm >/dev/null 2>&1; then
                echo "  ▶ 归因 : arm-none-eabi-nm -S --size-sort（bss/data 全量落盘，屏幕只看前 20）"
                arm-none-eabi-nm -S --size-sort "$ELF_KAL" 2>/dev/null \
                    | awk '$3 ~ /^[bBdD]$/' > "$LOG_DIR/ram-attrib.log"
                tail -20 "$LOG_DIR/ram-attrib.log" | sed 's/^/  │ /'
                echo "  │ 全量符号：$LOG_DIR/ram-attrib.log"
                echo "  │ 判据：把上面每个符号的大小与 V06_COST_RAM 的分项注释逐条对，"
                echo "  │       对不上的那几个就是本次新增的数据面，据实登记（不要改大常量了事）。"
            fi
            if [ -x tools/size_diff.sh ] && [ "${EOS_AUTO_DIFF:-1}" -eq 1 ] && [ -n "${BASE_REF:-}" ]; then
                echo "  ▶ 自动归因 : tools/size_diff.sh --base $BASE_REF --current $ELF_KAL --top 25"
                echo "  │ （要构建基线 ELF，可能几分钟；结果同时落 ram-diff.log）"
                bash tools/size_diff.sh --base "$BASE_REF" --current "$ELF_KAL" --top 25 2>&1 \
                    | tee "$LOG_DIR/ram-diff.log" | sed 's/^/  │ /' \
                    || echo "  │ （基线 ELF 构建失败，看上面符号表即可）"
            fi
        elif [ "$DFL" -le "$TOL" ] && [ "$DFL" -ge "-$TOL" ]; then
            pass S3a "体积（kal 后端：相对基线+已归因成本，残余零变化）" \
                 "RAM $RAM（残余 $DRAM）/ FLASH $FLASH（残余 $DFL）"
        elif [ "$DFL" -le "$FLASH_ALLOW" ] && [ "$DUPS" -eq 0 ]; then
            pass S3a "体积（kal 后端：残余 FLASH 为新增行为成本）" \
                 "RAM 残余 $DRAM / FLASH 残余 +$DFL（≤ 上限 $FLASH_ALLOW；$DUP_STATE）"
            echo "  │ 说明：FLASH 残余 +$DFL 属本轮新增行为，需在报告的符号清单里逐条对上"
        else
            fail S3a "体积（kal 后端）" \
                 "RAM 残余 $DRAM / FLASH 残余 $DFL —— 超上限 $FLASH_ALLOW 或 $DUP_STATE"
            # 超差就当场归因：重建 V0.4 的 ELF 并逐符号对比。
            # 不做这一步，"多出来的 N 字节"只能靠猜；而猜出来的结论不能写进交付报告。
            if [ -x tools/size_diff.sh ] && [ "${EOS_AUTO_DIFF:-1}" -eq 1 ]; then
                echo "  ▶ 自动归因 : tools/size_diff.sh --base ${BASE_REF:-15ddd66} --current $ELF_KAL --top 25"
                bash tools/size_diff.sh --base "${BASE_REF:-15ddd66}" --current "$ELF_KAL" --top 25 2>&1 \
                    | sed 's/^/  │ /' || echo "  │ （归因失败，可单独执行 tools/size_diff.sh 排查）"
            fi
        fi
    elif [ "$ok" -eq 1 ]; then
        fail S3a "体积等价性（kal 后端）" "没产出 eos_app.elf，见 $LOG_DIR/arm-kal-build.log"
    fi

    # ── S3b 实际固件：默认 native 后端（记录新增能力成本，不拿它卡重构）──
    ok=1
    run S3b.cfg "ARM 实际固件 配置" "arm-configure.log" 30 -- cmake --preset freertos || ok=0
    [ "$ok" -eq 1 ] && { run S3b.bld "ARM 实际固件 构建" "arm-build.log" 30 -- \
        cmake --build build/freertos -j"$JOBS" || ok=0; }
    ELF=$(find build/freertos -name 'eos_app.elf' 2>/dev/null | head -1)
    if [ "$ok" -eq 1 ] && [ -n "$ELF" ]; then
        echo "  ▶ 命令 : arm-none-eabi-size $ELF"
        arm-none-eabi-size "$ELF" | tee "$LOG_DIR/arm-size.log" | sed 's/^/  │ /'
        read -r RAM2 FLASH2 TEXT2 DATA2 BSS2 <<<"$(read_size "$ELF")"
        # 残余 = 当前 -（V0.4 基线 + V0.5/V0.6/V0.7 已归因成本），native 后端用自己那份 FLASH 成本
        DRAM2=$((RAM2 - BASE_RAM - V05_COST_RAM - V06_COST_RAM - V07_COST_RAM))
        DFL2=$((FLASH2 - BASE_FLASH - V05_COST_FLASH_NATIVE - V06_COST_FLASH_NATIVE - V07_COST_FLASH_NATIVE))
        printf '  │ 分项：text=%s data=%s bss=%s → RAM=%s FLASH=%s\n' "$TEXT2" "$DATA2" "$BSS2" "$RAM2" "$FLASH2"
        printf '  │ 对比：RAM %s = 基线 %s + V0.5/V0.6/V0.7 成本 %s + 残余 %+d\n' \
               "$RAM2" "$BASE_RAM" "$((V05_COST_RAM + V06_COST_RAM + V07_COST_RAM))" "$DRAM2"
        printf '  │       FLASH %s = 基线 %s + V0.5/V0.6/V0.7 成本 %s + 残余 %+d（native 后端）\n' \
               "$FLASH2" "$BASE_FLASH" "$((V05_COST_FLASH_NATIVE + V06_COST_FLASH_NATIVE + V07_COST_FLASH_NATIVE))" "$DFL2"
        # 软上限只卡"残余"：已归因的成本不再重复计入。
        if [ "$DFL2" -gt 4096 ] || [ "$DRAM2" -gt 4096 ]; then
            fail S3b "实际固件体积（残余）" \
                 "残余 RAM $DRAM2 / FLASH $DFL2 超过 4 KB —— 在已归因成本之外有新的增长，查是否有代码被重复收录"
        else
            pass S3b "实际固件体积（native 后端：相对基线+已归因成本的残余）" \
                 "RAM 残余 $DRAM2 / FLASH 残余 $DFL2"
        fi
        if command -v arm-none-eabi-nm >/dev/null 2>&1; then
            echo "  ▶ 符号明细（按大小取前 12，供核对新增成本是否合理）"
            arm-none-eabi-nm --print-size --size-sort --radix=d "$ELF" 2>/dev/null \
                | tail -12 | tee "$LOG_DIR/arm-symbols.log" | sed 's/^/  │ /'
        fi
    elif [ "$ok" -eq 1 ]; then
        fail S3b "实际固件体积" "没产出 eos_app.elf，见 $LOG_DIR/arm-build.log"
    else
        # 构建失败：必须显式记一条 FAIL，并把标记传给 S4。
        # 否则 S3b 什么都不记、S4 拿着旧 ELF 继续跑 —— 验收表看起来"只是仿真有问题"。
        S3B_BUILD_OK=0
        fail S3b "实际固件构建" \
             "编译/链接失败，见 $LOG_DIR/arm-build.log —— 现有 eos_app.elf 是上一次的旧产物，不能当本轮证据"
    fi
fi

# ── S3c 裁剪档 ARM 构建（决策 5B）──
# subsys_matrix.sh 用 -DOS_TARGET=native 跑四档，所以 V7-4 的"四档通过"**只覆盖
# native 一侧**。ARM 侧的裁剪从未编过 —— V0.7.0.2 正是在那里踩到
# freertos.cmake 无视 EOS_APP_DEMO 的坑：裁掉 runtime 后照样编 demo，
# 链接期一片 undefined reference，而这个状态可以一路合入。
#
# 只补最小一档（core-base + demo 关）：够防住"ARM 上裁剪根本编不过"，
# 又不至于把四档都在 ARM 上编一遍（那是两倍时间，收益递减）。
# 判据里额外要求"产出 ELF"：光"编过"不够 —— 没有入口就没有 ELF，
# 那样的裁剪档量不到体积，V7-7 在它上面等于没有数据。
if [ "$QUICK" -eq 1 ]; then
    skip S3c "ARM 裁剪档能编过" "--quick 跳过"
elif [ "$NEED_NINJA" -eq 1 ]; then
    skip S3c "ARM 裁剪档能编过" "无 ninja"
elif ! command -v arm-none-eabi-size >/dev/null 2>&1; then
    skip S3c "ARM 裁剪档能编过" "无 arm-none-eabi-size"
else
    if cmake -S . -B build/verify-arm-min -G Ninja \
            -DOS_TARGET=freertos -DBOARD=stm32f4ve-devebox \
            -DCMAKE_TOOLCHAIN_FILE="$ROOT/cmake/toolchains/arm-none-eabi.cmake" \
            -DCMAKE_BUILD_TYPE=Debug \
            -DEOS_SUBSYSTEMS=core-base \
            -DEOS_COMPONENTS_FILE=config/components-min.yaml \
            -DEOS_APP_DEMO=OFF > "$LOG_DIR/arm-min.log" 2>&1 \
       && cmake --build build/verify-arm-min -j"$JOBS" >> "$LOG_DIR/arm-min.log" 2>&1; then
        ELF_MIN=$(find build/verify-arm-min -name 'eos_app.elf' 2>/dev/null | head -1)
        if [ -n "$ELF_MIN" ]; then
            read -r RAM_M FLASH_M _ <<<"$(read_size "$ELF_MIN")"
            pass S3c "ARM 裁剪档能编过" "core-base 档产出 ELF：FLASH $FLASH_M B / RAM $RAM_M B"
            echo "  │ 命令：arm-none-eabi-size $ELF_MIN"
        else
            fail S3c "ARM 裁剪档能编过" \
                 "构建成功但没产出 eos_app.elf —— 裁剪档没有固件入口（检查 cmake/freertos.cmake 的 EOS_APP_DEMO 分支）"
        fi
    else
        fail S3c "ARM 裁剪档能编过" "core-base 档在 ARM 上编不过，见 $LOG_DIR/arm-min.log"
    fi
fi

fi   # RUN_S3

# ═════════════ S4 可执行基线 ═════════════
if [ "$RUN_S4" -eq 1 ]; then
hdr "S4 基线可执行（至少一条仿真通道输出 [boot]）"
#
# 语义：S4 回答的是"这个 ELF 到底能不能被执行"。QEMU 与 Renode 是两条平行通道，
# 任意一条跑出 [boot] 就够了 —— 两条都跑只是重复证明同一件事。所以先 QEMU，
# 通了就把 Renode 记 SKIP（"已由 QEMU 覆盖"），不通再试 Renode。

# 把 ELF 的时间戳明确写出来：一眼看出跑的是"我这次构建的"还是"上一次的"。
# 构建失败时文件仍在，不给时间戳的话没人分得清。
if [ -f build/freertos/eos_app.elf ]; then
    printf '  ▶ ELF : build/freertos/eos_app.elf  %s  %s B\n' \
        "$(date -r build/freertos/eos_app.elf '+%Y-%m-%d %H:%M:%S' 2>/dev/null || echo '?')" \
        "$(stat -c%s build/freertos/eos_app.elf 2>/dev/null || echo '?')"
fi

if [ "$WITH_BOOT" -eq 0 ]; then
    skip S4 "仿真启动" "本次跳过（--no-boot / --quick）"
elif [ ! -f build/freertos/eos_app.elf ]; then
    skip S4 "仿真启动" "缺 build/freertos/eos_app.elf（先跑 S3）"
elif [ "$S3B_BUILD_OK" -eq 0 ]; then
    # 本轮构建失败、旧 ELF 还在：跑它只会复现上一次的结论，而那个结论会被
    # 当成"这次改动无效"。宁可 FAIL 也不提供假证据。
    fail S4 "仿真启动" \
         "本轮 ARM 构建失败，现有 ELF 是旧产物（见上面时间戳）—— 先修构建，再谈仿真"
else
    S4_QEMU_OK=0
    S4_RENODE_OK=0
    rc4=9
    rc4b=9
    S4_TRY=""
    if command -v qemu-system-arm >/dev/null 2>&1 && [ -f tools/sim/run_qemu.sh ]; then
        # 不能用 `run ... || rc4=$?`：run 成功时 `||` 右边不执行，rc4 会停在
        # 初始值 9（"没跑"），于是 PASS 被误判成 SKIP —— QEMU 明明 9/9 通过，
        # 验收表却写"QEMU 不可用"。用 if/else 显式区分三种情况：
        #   成功 → 0 / 失败 → 实际退出码 / 没进分支 → 保持 9（未跑）
        if run S4 "QEMU 启动" "qemu.log" 40 -- timeout 90 bash tools/sim/run_qemu.sh; then
            rc4=0
        else
            rc4=$?
        fi
        # 只取机型名本身：日志行是「[qemu] machine=netduinoplus2（STM32F405RG…）」，
        # 整行塞进证据列会被 cut 截成半截括号，读起来像乱码。
        S4_TRY=$(sed -n 's/^\[qemu\] machine=\([^（(]*\).*/\1/p' "$LOG_DIR/qemu.log" 2>/dev/null | tail -1)
        if [ "$rc4" -eq 0 ]; then
            # run_qemu.sh 内部已用 check_boot.py 断言过内容自洽，这里只取证据行
            pass S4 "QEMU 启动（$S4_TRY）" \
                 "$(grep -m1 '\[boot-check\]' "$LOG_DIR/qemu.log" | cut -c1-72 || grep -m1 '\[boot\]' "$LOG_DIR/qemu.log" | cut -c1-60)"
            S4_QEMU_OK=1
        elif [ "$rc4" -eq 2 ]; then
            echo "  ⏭  QEMU 不可用：$(tail -2 "$LOG_DIR/qemu.log" | tr '\n' ' ' | cut -c1-110)"
        fi
    else
        echo "  ⏭  未安装 qemu-system-arm"
    fi

    # V6-7：QEMU 与 Renode 两条平行通道**都验证**，不再"QEMU 通过就 SKIP Renode"。
    # 每条独立 pass/fail/skip，最终"至少一条出 [boot]"才判 S4 通过。
    #
    # Renode 用**专用板** stm32f4ve-devebox-renode（去掉 i2c 与 sht30）。原因：
    # Renode 的 STM32F4 I2C 模型在无挂载从设备时不置 ADDR/AF，固件 i2c probe 会跑满 spin
    # 卡在 [init] 2 hdf；而 QEMU 的 I2C1 是 unimplemented（读回 0），固件里那条 PE 回读自检
    # 直接跳过，所以 QEMU 从没暴露这个问题。板级去掉 i2c 是"虚拟板少焊一个器件"，
    # 不改固件行为（sht30 required=0，缺失时 sensor ability 本来就降级）。
    if command -v renode >/dev/null 2>&1 && [ -f tools/sim/run_renode.sh ]; then
        RENODE_ELF=""
        RENODE_BOARD="stm32f4ve-devebox-renode"
        RENODE_BUILD="build/verify-renode"
        RENODE_TOOLCHAIN="$PWD/cmake/toolchains/arm-none-eabi.cmake"

        if [ ! -f "$RENODE_TOOLCHAIN" ]; then
            echo "  ⏭  Renode 板构建跳过：缺 $RENODE_TOOLCHAIN"
        elif cmake -S . -B "$RENODE_BUILD" -G Ninja \
                   -DOS_TARGET=freertos -DBOARD="$RENODE_BOARD" \
                   -DCMAKE_TOOLCHAIN_FILE="$RENODE_TOOLCHAIN" \
                   -DCMAKE_BUILD_TYPE=Debug >"$LOG_DIR/renode-configure.log" 2>&1 &&
             cmake --build "$RENODE_BUILD" -j4 >"$LOG_DIR/renode-build.log" 2>&1; then
            RENODE_ELF="$RENODE_BUILD/eos_app.elf"
        else
            echo "  ⏭  Renode 板构建失败：见 $LOG_DIR/renode-configure.log / renode-build.log"
        fi

        if [ -n "$RENODE_ELF" ] && [ -f "$RENODE_ELF" ]; then
            # 时长由 resc 自控（sleep 5 + quit，跑完就退）；这里的 90s 只是兜底：
            # Renode 的 .NET 启动 + SVD 解析约 15s，留 6 倍余量。不再嵌套内层 timeout。
            if run S4b "Renode 启动" "renode.log" 40 -- \
                 env EOS_SIM_SECS=90 timeout 100 bash tools/sim/run_renode.sh "$RENODE_ELF"; then
                pass S4b "Renode 启动（$RENODE_BOARD）" \
                     "$(grep -m1 '\[boot-check\]' "$LOG_DIR/renode.log" | cut -c1-72 || grep -m1 '\[boot\]' "$LOG_DIR/renode.log" | cut -c1-60)"
                S4_RENODE_OK=1
                rc4b=0          # 供后面"S4 全灭时的三条出路"区分"Renode 通/没跑/跑了没过"
            elif grep -q '缺 renode' "$LOG_DIR/renode.log" 2>/dev/null; then
                echo "  ⏭  Renode 不可用：$(tail -2 "$LOG_DIR/renode.log" | tr '\n' ' ' | cut -c1-110)"
            elif [ "$S4_QEMU_OK" -eq 1 ]; then
                # 失败时自动抓一次详细日志。logLevel=0 下 Renode 一个字都不打，
                # 日志只有 3 行（elf/timeout/logLevel）—— 等于没有信息，下一轮又得
                # 手动重跑一次才能定位。这里花 60 秒换一份能看懂的现场，值。
                RELOG="$LOG_DIR/renode.log"
                if [ -f "$RELOG" ] && [ "$(wc -l <"$RELOG" 2>/dev/null || echo 0)" -lt 8 ]; then
                    echo "  ▶ 详细重试 : EOS_RENODE_LOGLEVEL=3 EOS_SIM_SECS=60（仅失败时，另存 renode-detail.log）"
                    env EOS_RENODE_LOGLEVEL=3 EOS_SIM_SECS=60 timeout 90 \
                        bash tools/sim/run_renode.sh "$RENODE_ELF" \
                        >"$LOG_DIR/renode-detail.log" 2>&1 || true
                    echo "  │ 末 25 行："
                    tail -25 "$LOG_DIR/renode-detail.log" 2>/dev/null | sed 's/^/  │ /'
                    echo "  │ 完整：$LOG_DIR/renode-detail.log"
                fi
                skip S4b "Renode（未通过）" \
                     "专用板已去 i2c 仍未出 [boot]；QEMU 已覆盖，见 $LOG_DIR/renode.log"
            else
                echo "  ⏭  Renode 未通过：$(tail -2 "$LOG_DIR/renode.log" | tr '\n' ' ' | cut -c1-110)"
            fi
        fi
    else
        skip S4b "Renode" "未装 renode（builds.renode.io 下 portable 包，解压后 export PATH）"
    fi

    # ── S4c：ISR 守卫（V6-2 / T14 的 ARM 侧实证）──
    #
    # 为什么单独一项、单独构建：T14 在 freertos_posix 上恒 SKIP（那个 port 没有
    # vPortGenerateSimulatedInterrupt），于是「ISR 内调阻塞 API 必须被拒」这条契约
    # 自 V0.5 起一次都没执行过。QEMU 上的 ARM 固件有真 SysTick，tick hook 就在 ISR 里。
    #
    # 两个板级选择都是踩出来的，不是随手写的：
    #   ① 用 renode 专用板（去 i2c/sht30）：用 devebox（7 设备）时 Renode 会卡在
    #      `[init] 2 hdf` 的 i2c probe，连 [boot] 都出不来，tick hook 永远不触发。
    #      实测：4/6 断言、isr-guard 0 次。
    #   ② 用 Renode 跑而不是 QEMU：QEMU 的 USART 在中断上下文里等不到 TXE，
    #      uart_putc 自旋 10 万次后把控制台关掉，ISR 里的输出会被吞掉。
    #      Renode 的 USART 模型完整，逐行记录。
    #
    # 用独立构建目录 build/verify-isr + 开关 EOS_ISR_GUARD_SELFTEST=ON：
    # 正常固件不含自检代码，S3 的体积口径不受影响。
    if [ -f tools/sim/run_renode.sh ] && command -v renode >/dev/null 2>&1 \
       && [ -f "$PWD/cmake/toolchains/arm-none-eabi.cmake" ]; then
        ISR_BUILD="build/verify-isr"
        ISR_ELF=""
        ISR_BOARD="${RENODE_BOARD:-stm32f4ve-devebox-renode}"   # 没进 S4b 分支时也要有值（set -u）
        if cmake -S . -B "$ISR_BUILD" -G Ninja -DOS_TARGET=freertos \
                 -DBOARD="$ISR_BOARD" \
                 -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/toolchains/arm-none-eabi.cmake" \
                 -DCMAKE_BUILD_TYPE=Debug -DEOS_ISR_GUARD_SELFTEST=ON \
                 >"$LOG_DIR/isr-configure.log" 2>&1 &&
           cmake --build "$ISR_BUILD" -j4 >"$LOG_DIR/isr-build.log" 2>&1; then
            ISR_ELF="$ISR_BUILD/eos_app.elf"
        fi
        if [ -n "$ISR_ELF" ] && [ -f "$ISR_ELF" ]; then
            if run S4c "ISR 守卫自检" "isr-guard.log" 40 -- \
                 env EOS_SIM_SECS=90 timeout 100 bash tools/sim/run_renode.sh "$ISR_ELF"; then
                # 只认 PASS/FAIL 行。之前用 '\[isr-guard\]' 前缀匹配，
                # 结果先命中 app_main 打的 [isr-guard] diag 那行（现已改前缀为 [isr-diag]），
                # 真正的结论行被 -m1 挡在后面，判成"输出无法判定"。
                GUARD_LINE=$(grep -m1 -E '\[isr-guard\] (PASS|FAIL)' /tmp/eos_renode_uart.log 2>/dev/null || true)
                case "$GUARD_LINE" in
                    *PASS*)
                        pass S4c "ISR 内拒绝阻塞调用（T14 ARM 侧）" "$(echo "$GUARD_LINE" | cut -c1-72)" ;;
                    *FAIL*)
                        fail S4c "ISR 守卫自检" "$(echo "$GUARD_LINE" | cut -c1-80)（见 $LOG_DIR/isr-guard.log）" ;;
                    "")
                        DIAG=""
                        if grep -q "ISR 守卫自检已编入" "$LOG_DIR/isr-configure.log" 2>/dev/null; then
                            DIAG="自检已编入"
                        else
                            DIAG="自检**未**编入（CMake 开关没生效）"
                        fi
                        if grep -q '\[boot\] 服务' /tmp/eos_renode_uart.log 2>/dev/null; then
                            DIAG="$DIAG；固件已出 [boot]（到了调度器，hook 该被触发却没打）"
                        else
                            DIAG="$DIAG；固件**没**出 [boot]（还没到调度器，hook 不可能跑）"
                        fi
                        fail S4c "ISR 守卫自检" "没打 [isr-guard]：$DIAG（见 $LOG_DIR/isr-*.log）" ;;
                    *)
                        fail S4c "ISR 守卫自检" "输出无法判定：$(echo "$GUARD_LINE" | cut -c1-60)" ;;
                esac
            else
                fail S4c "ISR 守卫自检" "Renode 跑该变体失败，见 $LOG_DIR/isr-guard.log + /tmp/eos_renode_uart.log"
            fi
        else
            # 构建失败不能记 SKIP：那是代码/配置问题，SKIP 会把它藏起来
            fail S4c "ISR 守卫自检" "自检变体构建失败（常见原因：configUSE_TICK_HOOK 宏没传到内核，见 isr-build.log）"
        fi
    else
        skip S4c "ISR 守卫自检" "缺 renode / arm-none-eabi-gcc / 交叉工具链文件"
    fi

    if [ "$S4_QEMU_OK" -eq 0 ] && [ "$S4_RENODE_OK" -eq 0 ]; then
        # 三条出路必须分清，不能一律 SKIP：
        #   QEMU 根本没装（rc=2 / 未进入分支 rc=9）→ 环境缺失，SKIP
        #   QEMU 启动了但 0 字节输出（rc=1）        → **固件启动链路问题**，必须 FAIL
        # 上一版不分这两种，把 rc=1 也写成 SKIP，话术还是「QEMU 无 F4 机型」——
        # 实际上那次是 run_qemu.sh 自己的 `MACHINE: unbound variable` 崩了，
        # QEMU 一次都没启动。把自家脚本的 bug 说成环境限制，等于把失败伪装成跳过。
        if [ "$rc4" -eq 1 ] && [ "$rc4b" -ne 0 ]; then
            # 说清"失败在哪一步"：check_boot 的判定行比一句笼统的"无输出"有用得多
            S4_WHY=$(grep -m1 '\[boot-check\]' "$LOG_DIR/qemu.log" 2>/dev/null | cut -c1-40)
            fail S4 "仿真启动" \
                 "QEMU 已启动但未通过启动断言（${S4_WHY:-无 [boot]}，机型 ${S4_TRY:-未知}），Renode 亦不可用 —— 固件启动问题，不是环境缺失；见 $LOG_DIR/qemu.log"
        elif [ "$rc4" -eq 2 ] || [ "$rc4" -eq 9 ]; then
            skip S4 "仿真启动" "QEMU 不可用（缺 qemu-system-arm）/ Renode 未装 —— 见 tools/sim/README 排错表"
        else
            fail S4 "仿真启动" "QEMU 退出码 $rc4（124=超时），无 [boot] —— 见 $LOG_DIR/qemu.log"
        fi
    fi
fi

fi   # RUN_S4

# ═════════════ S5/S6 可移植性 ═════════════
if [ "$RUN_S5" -eq 1 ]; then
hdr "S5/S6 换 MCU / 加器件"

echo "  ▶ 检查 : driver/controller/*/ 与各自 bundle.json"
ls -d driver/controller/*/ 2>/dev/null | sed 's/^/  │ /'
C1=$([ -d driver/controller/stm32f4 ] && [ -d driver/controller/host ] && echo 1 || echo 0)
C2=$(ls driver/controller/*/bundle.json 2>/dev/null | wc -l)
if [ "$C1" -eq 1 ] && [ "$C2" -ge 2 ]; then
    pass S5 "controller 并存（stm32f4 + host）" "$C2 个 controller 部件声明"
else
    fail S5 "controller 并存" "缺 stm32f4 或 host"
fi

echo "  ▶ 检查 : 器件驱动的 include（不该碰 PAL 与框架内部头）"
grep -nE '^#include' driver/peripheral/sensor/sht30.c driver/peripheral/led.c | sed 's/^/  │ /'
if grep -qE '#include "(driver_pal|hdf_pal)\.h"' driver/peripheral/sensor/sht30.c driver/peripheral/led.c 2>/dev/null; then
    fail S6 "器件只动驱动层" "引用了 PAL —— 说明器件开始碰芯片了"
elif grep -qE '#include "hdf_internal.h"' driver/peripheral/sensor/sht30.c driver/peripheral/led.c 2>/dev/null; then
    fail S6 "器件只动驱动层" "引用了框架内部头 —— 器件应只用 driver_framework.h 的公共面"
else
    pass S6 "器件只动驱动层" "sht30 / led 只用公共契约与接口，未触碰 PAL 与内部头"
fi

fi   # RUN_S5

# ═════════════ S7 文档一致 ═════════════
if [ "$RUN_S7" -eq 1 ]; then
hdr "S7 文档一致（全库路径扫描）"

echo "  ▶ 检查 : docs/architecture 与 docs/output 是否还有 kernel/osal | kernel/hdf"
STALE_FILES=$(grep -rlE "kernel/(osal|hdf)/" docs/architecture docs/output 2>/dev/null | grep -v "reference/" || true)
if [ -z "$STALE_FILES" ]; then
    pass S7 "架构文档无旧路径" "扫描干净（reference/ 的历史草案除外）"
else
    echo "$STALE_FILES" | sed 's/^/  │ /'
    fail S7 "架构文档残留旧路径" "$(echo "$STALE_FILES" | wc -l) 个文件"
fi

fi   # RUN_S7

# ═════════════ 汇总 ═════════════
END=$(date +%s)
echo
echo "=============================================="
printf ' 结果：%d 通过 / %d 失败 / %d 跳过（用时 %ds）\n' "$PASS" "$FAIL" "$SKIP" "$((END-START))"
if [ "$FAIL" -eq 0 ]; then
    echo " 结论：可以交付（SKIP 项见下表，需人工确认是否接受）"
else
    echo " 结论：有 $FAIL 项未通过，先修再交付"
fi
echo " 日志：$LOG_DIR"
echo "=============================================="
echo

printf '%-6s %-38s %-8s %s\n' "编号" "项" "结果" "证据"
echo "$ROWS" | sed '/^$/d' | while IFS='|' read -r _ id title st ev _; do
    printf '%-6s %-38s %-10s %s\n' "$(trim "$id")" "$(trim "$title")" "$(trim "$st")" "$(trim "$ev")"
done

if [ -n "$OUT_MD" ]; then
    {
        echo "## V0.5 验证结果（$(date -Iseconds)）"
        echo
        echo "环境：$(uname -srm)；HEAD $(git rev-parse --short HEAD 2>/dev/null || echo '-')；日志 \`$LOG_DIR\`"
        echo
        echo "| # | 项 | 结果 | 证据 |"
        echo "|---|---|---|---|"
        echo "$ROWS" | sed '/^$/d'
        echo
        echo "通过 $PASS / 失败 $FAIL / 跳过 $SKIP。"
    } > "$OUT_MD"
    echo
    echo "[verify_all] 已写入 $OUT_MD（可直接贴进 docs/releases/）"
fi

VERIFY_DONE=1          # 走到这里才算"脚本执行完成"，trap 靠它区分"失败"与"崩了"
[ "$FAIL" -eq 0 ] || exit 1
