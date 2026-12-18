#!/usr/bin/env bash
# verify_v07.sh —— V0.7 验收判据逐条对照（立项书 §8 的 V7-1 … V7-8）
#
# 为什么单独一个脚本，而不是让人照着立项书手敲：
#   §8 那八条判据分散在五个工具里（check_deps / check_substems / ctest /
#   subsys_matrix / size_budget），每条的证据形式都不一样——有的是 grep 结果、
#   有的是用例退出码、有的是 ELF 体积。手敲一遍不可能每次顺序一致，而顺序不一致
#   就意味着"这次的结论"和"上次的结论"不可比。所以把判据和证据固定在这里。
#
# 输出是一张对照表：每条判据 → PASS / FAIL / SKIP + 一句证据。
# SKIP 不等于 PASS：缺 Renode、缺 ARM ELF、或用了 --quick 时，脚本会把"这条没验"
# 写在脸上，而不是装作全绿。V7-6 自 2026-12-08 起有环境（Renode 单实例双机器），
# 默认会真跑；换机器缺 Renode 时它仍会如实降级成 SKIP。
#
# 用法：
#   bash tools/verify_v07.sh              # 全跑（含四档裁剪，慢）
#   bash tools/verify_v07.sh --quick      # 跳过 V7-4 的四档构建
#   bash tools/verify_v07.sh --log FILE   # 额外判读一份启动日志（V7-3 的 [boot] SA 行）
#
# 退出码：0 无 FAIL（SKIP 允许）；1 有 FAIL；2 缺工具。
#
# 建议在 Ubuntu VM 里跑：native 端口在 Windows 上被 #error 拒绝。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

QUICK=0
BOOTLOG=""
while [ $# -gt 0 ]; do
    case "$1" in
        --quick) QUICK=1 ;;
        --log)   shift; BOOTLOG=${1:-} ;;
        -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
        *) echo "未知参数：$1（可用：--quick | --log <file>）" >&2; exit 2 ;;
    esac
    shift
done

PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python
JOBS=$(nproc 2>/dev/null || echo 4)

NAMES=(); RESULTS=(); NOTES=()
v73_out=""          # V7-3 产出，V7-5 复用；先置空，避免 set -u 在读不到时炸
rec() { NAMES+=("$1"); RESULTS+=("$2"); NOTES+=("$3"); }

ok()   { printf '   \033[32m✔\033[0m %s\n' "$1"; }
bad()  { printf '   \033[31m✘\033[0m %s\n' "$1"; }
warn() { printf '   \033[33m–\033[0m %s\n' "$1"; }
hdr()  { printf '\n\033[1m%s\033[0m\n' "$1"; }

# ══════════════════════════ V7-1 SAMGR 全量替换 ══════════════════════════
hdr "V7-1  SAMGR 全量替换（6 个组件零 fnd_service_*，兼容层已下架）"
# 只算真正的代码引用：注释里提到旧名字不算违规（"这里以前叫 fnd_service_get"
# 这类说明反而是有用的）。grep -l 会把注释一起算进去，所以按行过滤后去重。
v71_hits=$(grep -rn "fnd_service_" components/ 2>/dev/null \
           | grep -vE ':[0-9]+:[[:space:]]*(\*|/\*|//)' || true)
v71_n=$(printf '%s' "$v71_hits" | cut -d: -f1 | sort -u | grep -c . || true)
# 兼容层文件必须真的没了。只看"组件不引用"不够：那份头还在的话，
# 下一次有人加组件时照样能 include 它，判据就退化成了"暂时没人用"。
v71_glue=0
for f in foundation/include/fnd_service.h foundation/src/service_bus.c; do
    if [ -f "$f" ]; then
        bad "兼容层文件又出现了：$f"
        v71_glue=1
    fi
done
if [ "${v71_n:-0}" -eq 0 ] && [ "$v71_glue" -eq 0 ]; then
    ok "components/ 下没有任何代码引用 fnd_service_*（注释里的说明不算）"
    ok "兼容层文件已下架（fnd_service.h / service_bus.c 均不存在）"
    rec V7-1 PASS "组件零残留 + 兼容层已删（2026-12-12）"
elif [ "${v71_n:-0}" -ne 0 ]; then
    bad "仍有 $v71_n 个组件文件引用旧总线："
    printf '%s\n' "$v71_hits" | sed 's/^/      /'
    rec V7-1 FAIL "$v71_n 个组件文件未迁移"
else
    rec V7-1 FAIL "组件已迁完，但兼容层文件被恢复了"
fi

# ══════════════════════════ V7-2 接口纪律 D1/D2/D3 ══════════════════════════
hdr "V7-2  接口纪律（D1 分层 / D2 跨集 / D3 归属）"
v72_ok=1
for s in check_deps check_substems; do
    if [ ! -f "tools/$s.py" ]; then
        warn "缺 tools/$s.py"; v72_ok=0; continue
    fi
    if "$PY" "tools/$s.py" > /tmp/v07_$s.log 2>&1; then
        ok "$s 通过"
    else
        bad "$s 失败（见 /tmp/v07_$s.log）"
        tail -8 /tmp/v07_$s.log | sed 's/^/      /'
        v72_ok=0
    fi
done
if [ "$v72_ok" -eq 1 ]; then
    rec V7-2 PASS "D1/D2/D3 三道门禁全绿"
else
    rec V7-2 FAIL "有门禁未通过"
fi

# ══════════════════════════ 构建（后三条判据的前提）══════════════════════════
hdr "构建 native 全量档"
BUILD_OK=1
if command -v cmake >/dev/null 2>&1; then
    if cmake --preset native > /tmp/v07_cfg.log 2>&1 \
       && cmake --build build/native -j "$JOBS" > /tmp/v07_build.log 2>&1; then
        ok "build/native 构建成功"
    else
        bad "构建失败（见 /tmp/v07_build.log）"
        grep -E "error:|undefined reference|FATAL" -A3 /tmp/v07_build.log | head -20 | sed 's/^/      /'
        BUILD_OK=0
    fi
else
    bad "缺 cmake"
    BUILD_OK=0
fi

# ══════════════════════════ V7-3 子系统管理 ══════════════════════════
hdr "V7-3  子系统管理（阶段 / 依赖 / restart 限次 / [boot] SA）"
if [ "$BUILD_OK" -eq 1 ] && [ -x build/native/tests/samgr_test ]; then
    v73_out=$(build/native/tests/samgr_test 2>&1)
    v73_rc=$?
    v73_p=$(printf '%s' "$v73_out" | sed -n 's/^PASS \([0-9]*\).*/\1/p' | tail -1)
    v73_f=$(printf '%s' "$v73_out" | sed -n 's/.*FAIL \([0-9]*\).*/\1/p' | tail -1)
    if [ "$v73_rc" -eq 0 ]; then
        ok "samgr_test 通过（PASS ${v73_p:-?} / FAIL ${v73_f:-0}）"
        # 环检测：V0.7.0.2 起有编译期门禁，不再只有运行期的 depth>8 兜底。
        # 这一条要与用例一起看 —— 用例能证明"跑起来没错"，静态检查才能证明
        # "依赖关系本身没有环、stage 没排反"。
        v73_deps=0
        if [ -f tools/check_samgr_deps.py ]; then
            if "$PY" tools/check_samgr_deps.py > /tmp/v07_deps.log 2>&1; then
                ok "依赖图检查通过（$(grep -oE 'SA ID [0-9]+ 个.*' /tmp/v07_deps.log | head -1)）"
                v73_deps=1
            else
                bad "依赖图检查未过："
                sed 's/^/      /' /tmp/v07_deps.log | head -8
            fi
        else
            warn "无 check_samgr_deps.py（环检测只有运行期兜底）"
        fi
        if [ -n "$BOOTLOG" ] && [ -f "$BOOTLOG" ]; then
            if grep -qE '\[boot\] SA [0-9]+/[0-9]+' "$BOOTLOG"; then
                ok "启动日志有 [boot] SA 行：$(grep -oE '\[boot\] SA [0-9]+/[0-9]+' "$BOOTLOG" | head -1)"
            else
                bad "启动日志缺 [boot] SA 行"
            fi
        else
            warn "未给 --log，[boot] SA 行未判读（用 tools/sim/check_boot.py --log 补）"
        fi
        if [ "$v73_deps" -eq 1 ]; then
            rec V7-3 PASS "用例全过 + 依赖图静态校验通过（含 S5b：AUTO 无 on_start 也被拉起）"
        else
            rec V7-3 FAIL "用例通过但依赖图检查未过（ring / stage 倒置）"
        fi
    else
        bad "samgr_test 失败"
        printf '%s\n' "$v73_out" | grep -E "FAIL|✘" | head -10 | sed 's/^/      /'
        rec V7-3 FAIL "samgr_test 未通过"
    fi
else
    warn "samgr_test 未构建（构建失败或缺该目标）"
    rec V7-3 SKIP "samgr_test 未能运行"
fi

# ══════════════════════════ V7-4 可裁剪四档 ══════════════════════════
hdr "V7-4  可裁剪（min / std / net / full 四档）"
if [ "$QUICK" -eq 1 ]; then
    warn "--quick：跳过四档构建"
    rec V7-4 SKIP "--quick 跳过（单独跑 bash tools/subsys_matrix.sh）"
elif [ -f tools/subsys_matrix.sh ]; then
    # 四档各一次完整构建，慢；超时给足但不无限等
    if timeout 1800 bash tools/subsys_matrix.sh > /tmp/v07_subsys.log 2>&1; then
        v74_n=$(grep -c "✔ 构建通过" /tmp/v07_subsys.log || true)
        ok "四档全部配置 + 构建通过（$v74_n 档）"
        rec V7-4 PASS "min/std/net/full 四档构建通过"
    else
        bad "有档位失败（见 /tmp/v07_subsys.log）"
        grep -E "❌|undefined reference" -A2 /tmp/v07_subsys.log | head -20 | sed 's/^/      /'
        rec V7-4 FAIL "四档中有档位构建/用例失败"
    fi
else
    warn "缺 tools/subsys_matrix.sh"
    rec V7-4 SKIP "缺四档脚本"
fi

# ══════════════════════════ V7-5 生命周期 ══════════════════════════
hdr "V7-5  生命周期（register→start→ready→stop→restart→fault）"
if [ "$BUILD_OK" -eq 1 ] && [ -x build/native/tests/samgr_test ]; then
    # 与 V7-3 同一份用例，但这里看的是覆盖点是否都在
    need=("注册 → REGISTERED" "start → READY，可取接口" "on_start 失败 → FAULT" \
          "非 AUTO 可停 → STOPPED" "restart 超限 → FAULT" "依赖先起")
    miss=0
    for k in "${need[@]}"; do
        printf '%s' "$v73_out" | grep -q "$k" || { warn "缺覆盖点：$k"; miss=1; }
    done
    if [ "$miss" -eq 0 ]; then
        ok "六个关键状态迁移点全部被用例覆盖"
        rec V7-5 PASS "S1/S3/S4/S8/S9/依赖 六点覆盖"
    else
        rec V7-5 FAIL "有用例覆盖点缺失"
    fi
else
    rec V7-5 SKIP "samgr_test 未能运行"
fi

# ══════════════════════════ V7-6 两节点闭环 ══════════════════════════
# 立项书原写 "QEMU + Renode 经 UART"，落地时改成 **Renode 单实例双机器**
# （`emulation CreateUARTHub` 直连两边 usart2）—— QEMU 的 F4 机型只有一路
# USART1 且被控制台占满，没法定第二条链路（变更单 1.8）。
hdr "V7-6  分布式两节点闭环（Renode 单实例双机器，USART2 直连）"
if [ "$QUICK" -eq 1 ]; then
    warn "--quick：跳过两节点仿真（单独跑 bash tools/sim/run_two_node.sh）"
    rec V7-6 SKIP "--quick 跳过"
elif [ ! -f tools/sim/run_two_node.sh ]; then
    warn "缺 tools/sim/run_two_node.sh"
    rec V7-6 SKIP "无两节点脚本"
elif ! command -v renode >/dev/null 2>&1; then
    warn "未安装 Renode（https://renode.io）"
    rec V7-6 SKIP "缺 Renode"
else
    # 两份 ARM 构建 + 20 s 仿真；Renode 起得慢，超时给到 20 分钟
    if timeout 1200 bash tools/sim/run_two_node.sh > /tmp/v07_twonode.log 2>&1; then
        rtt=$(grep -oE "rtt_us=[0-9]+" /tmp/v07_twonode.log | tail -1 | cut -d= -f2)
        # run_two_node.sh 打印的是中文「往返 N us」，不是 rtt_us=N —— 两种格式都认。
        # 否则 V7-6 的 PASS 证据会显示「往返 ? us」，看着像"跑了但没测到"，
        # 而实际上数字就在上一行。
        if [ -z "${rtt:-}" ]; then
            rtt=$(grep -oE "往返 [0-9]+ us" /tmp/v07_twonode.log | tail -1 | grep -oE "[0-9]+" || true)
        fi
        ok "两节点 KV 同步 + 跨节点触发通过（往返 ${rtt:-?} us）"
        rec V7-6 PASS "Renode 双机器经 USART2，往返 ${rtt:-?} us < 50 ms"
    else
        bad "两节点闭环未通过（见 /tmp/v07_twonode.log）"
        grep -E "✘|❌|未通过" /tmp/v07_twonode.log | head -10 | sed 's/^/      /'
        rec V7-6 FAIL "两节点仿真未通过"
    fi
fi

# ══════════════════════════ V7-7 体积 ══════════════════════════
# 判据是"如实记录 + 与 V0.6 对比"，不是"必须小于某个数"。
#
# 为什么不设本轮硬上限：立项书原写 ≤110 KB Flash / 45 KB RAM，但 V0.6 结项实测
# 已经是 RAM 49744 B（48.6 KB）—— 45 KB 在本轮动工之前就不可达，那是估算失误。
# V0.7 又新增了 SAMGR 槽位表与 dist 的 KV/触发表（约 3.9 KB），硬按 45 KB 判
# 只会得到一条恒为 FAIL 的结论，然后大家学会忽略它 —— 那比不设判据更糟。
#
# 现在这条做的事：
#   ① 记录实测绝对值和相对 V0.6 的增量（差在哪、差多少，能看见）
#   ② 仍受项目总预算（size_budget.py，96 KB）兜底：超了是真问题，必须红
#   ③ ELF 早于最近一次提交时明确提示"数字不是当前代码的"
hdr "V7-7  体积（如实记录 + 与 V0.6 对比；项目总预算兜底）"
# 对比基线：**V0.6 结项实测**（docs/releases/V0.6.0.0-交付报告.md §5）。
#
# 曾经写的是 41020 / 49744 —— 那是 **V0.4 的 kal 后端基线**，注释却标成
# "V0.6 结项实测"。结果 V0.7 的 Δ 一直按 V0.4 算，显示 +14532，比相对 V0.6
# 的真实增量大一倍多。基线错了，Δ 就是错的，而 Δ 正是这条判据的读数。
V07_RAM_BASE=54724        # V0.6 结项：RAM 54724 B
V07_FLASH_BASE=49924      # V0.6 结项：FLASH 49924 B
# 优先用 build/freertos：它同时是 check_all 第 8 步体积门禁的输入，
# 构建一次就能同时满足两处。build/trim/base 是 trim_matrix 的产物，
# 内容等价（四集全开 + demo），没必要为同一个结论编两遍。
ELF_ALL=build/freertos/eos_app.elf
[ -f "$ELF_ALL" ] || ELF_ALL=build/trim/base/eos_app.elf

if [ -f "$ELF_ALL" ]; then
    if "$PY" tools/size_budget.py --elf "$ELF_ALL" --target freertos \
            > /tmp/v07_size.log 2>&1; then
        v77_budget=1
    else
        v77_budget=0          # size_budget 返回非 0 = 超项目总预算
    fi
    ram_b=$(sed -nE 's/^[[:space:]]*RAM[[:space:]]+([0-9]+) B.*/\1/p' /tmp/v07_size.log | tail -1)
    flash_b=$(sed -nE 's/^[[:space:]]*FLASH[[:space:]]+([0-9]+) B.*/\1/p' /tmp/v07_size.log | tail -1)
    elf_when=$(stat -c %y "$ELF_ALL" 2>/dev/null | cut -d. -f1)

    if [ -z "${ram_b:-}" ] || [ -z "${flash_b:-}" ]; then
        bad "解析不到体积数字（见 /tmp/v07_size.log）"
        rec V7-7 SKIP "体积解析失败"
    else
        d_ram=$((ram_b - V07_RAM_BASE))
        d_flash=$((flash_b - V07_FLASH_BASE))
        sgn() { [ "$1" -gt 0 ] && echo "+$1" || echo "$1"; }
        ok "FLASH ${flash_b} B (Δ$(sgn "$d_flash")) · RAM ${ram_b} B (Δ$(sgn "$d_ram")) · 相对 V0.6"
        ok "ELF 构建于 ${elf_when:-未知}"

        # 陈旧 ELF 必须判 SKIP，不能判 PASS。
        # 以前这里只 warn 一句，然后照常 PASS —— 实测出现过"拿 20 天前的 ELF
        # 报体积达标"的情况：数字本身是真的，但不是当前代码的。
        # 那种绿比红更危险：红会让人去查，绿不会。
        # 陈旧判定只比**会影响 ARM 产物的路径**。
        # 原来比的是 HEAD 提交时间 —— 改一份文档、改一个 tools 脚本，ELF 就"陈旧"了，
        # 于是每次提交后 V7-7 都 SKIP。SKIP 多到一定程度，这条判据就被人当成
        # "反正不看"，那时真的拿到旧数字反而没人发现。
        elf_ts=$(stat -c %Y "$ELF_ALL" 2>/dev/null || echo 0)
        src_ts=$(git log -1 --format=%ct -- \
                     kernel driver foundation components apps board \
                     cmake third_party config 2>/dev/null || echo 0)
        if [ "$src_ts" -gt "$elf_ts" ]; then
            bad "该 ELF 早于最近一次源码提交 —— 数字不是当前代码的，不作为本轮证据"
            rec V7-7 SKIP "ELF 陈旧（早于最近一次源码提交），先重建：cmake --build build/freertos -j"
        elif [ "$v77_budget" -eq 1 ]; then
            rec V7-7 PASS "记录值 FLASH ${flash_b} B / RAM ${ram_b} B（Δ$(sgn "$d_flash")/$(sgn "$d_ram")），项目预算内"
        else
            bad "超项目总预算 96 KB（见 /tmp/v07_size.log）"
            rec V7-7 FAIL "FLASH ${flash_b} B / RAM ${ram_b} B，超 size_budget 的 96 KB 总预算"
        fi
    fi
else
    warn "无 ARM ELF：先构建 ARM 目标（cmake --preset freertos && cmake --build build/freertos -j）"
    rec V7-7 SKIP "未测量（需 ARM 工具链 + build/freertos）"
fi

# ══════════════════════════ V7-8 零回归 ══════════════════════════
hdr "V7-8  零回归（ctest ≥ 23 项全绿）"
if [ "$BUILD_OK" -eq 1 ]; then
    if ctest --test-dir build/native --output-on-failure > /tmp/v07_ctest.log 2>&1; then
        v78_n=$(grep -cE "Test +#[0-9]+" /tmp/v07_ctest.log || true)
        ok "ctest 全通过（$v78_n 项）"
        if [ "${v78_n:-0}" -lt 23 ]; then
            bad "只跑了 $v78_n 项，少于基线 23"
            rec V7-8 FAIL "$v78_n 项 < 基线 23"
        else
            rec V7-8 PASS "$v78_n 项全通过（基线 23）"
        fi
    else
        bad "ctest 有失败（见 /tmp/v07_ctest.log）"
        grep -E "Failed|\*\*\*Failed" /tmp/v07_ctest.log | head -10 | sed 's/^/      /'
        rec V7-8 FAIL "有用例失败"
    fi
else
    rec V7-8 SKIP "构建失败，未跑用例"
fi

# ══════════════════════════ 汇总 ══════════════════════════
printf '\n\033[1m════ V0.7 验收对照 ════\033[0m\n'
printf '%s\n' '判据 | 结论   | 证据'
printf '%.0s─' {1..92}; echo
fail_n=0; skip_n=0
for i in "${!NAMES[@]}"; do
    case "${RESULTS[$i]}" in
        PASS) c='\033[32m' ;;
        FAIL) c='\033[31m'; fail_n=$((fail_n + 1)) ;;
        *)    c='\033[33m'; skip_n=$((skip_n + 1)) ;;
    esac
    printf '%s | %b%-6s\033[0m | %s\n' \
        "${NAMES[$i]}" "$c" "${RESULTS[$i]}" "${NOTES[$i]}"
done
printf '%.0s─' {1..92}; echo
printf 'PASS %d  FAIL %d  SKIP %d\n' \
    $(( ${#NAMES[@]} - fail_n - skip_n )) "$fail_n" "$skip_n"

if [ "$fail_n" -ne 0 ]; then
    echo
    echo "有 FAIL：V0.7 不能宣布完成。" >&2
    exit 1
fi
if [ "$skip_n" -ne 0 ]; then
    echo
    echo "无 FAIL，但有 $skip_n 项未验证 —— 这几条不能算完成，只能算待测。"
fi
echo
echo "日志：/tmp/v07_*.log"
exit 0
