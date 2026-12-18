#!/usr/bin/env bash
# verify_sync.sh —— 一眼确认"当前工作区是不是 V0.5 最新版"（V0.5 时点判据）
#
# 为什么需要它：
#   V0.5 改了内核层结构（两个顶层子系统）、构建目标名（eos_kernel/eos_driver）、
#   驱动侧 OSAL（双后端）。光看 `git log` 分不清三件事：
#     a) 拉到没有（远端 → 本地）
#     b) 拉到的是不是 V0.5（还是停在 V0.4）
#     c) 这一版的批次提交齐不齐
#   判据 = 结构指纹（每条都能在 V0.4 / V0.5 之间区分）+ 版本号批次。
#   版本换了，指纹要跟着换：留着旧判据会让新版本每次跑都假红，
#   而假红的下场是整段判据被忽略 —— 那时真出问题也看不见。
#
# 只读约定：不改工作区、不建目录、不删文件。
#   唯一副作用是 `git fetch`（只更新 .git/refs，不动工作区），失败也继续。
#
# 用法：bash tools/verify_sync.sh            # 含联网比对（fetch，最多等 25 s）
#       bash tools/verify_sync.sh --no-net   # 跳过联网（CI / 门禁用）
# 退出码：0 = V0.4 且8个提交齐；1 = 代码旧或提交不齐；2 = 环境/路径问题

set -uo pipefail

NO_NET=0
for _a in "$@"; do
    case "$_a" in
        --no-net) NO_NET=1 ;;
        -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
        *) echo "未知参数：$_a（可用：--no-net）" >&2; exit 2 ;;
    esac
done

REPO=$(cd "$(dirname "$0")/.." 2>/dev/null && pwd) || { echo "找不到仓库根"; exit 2; }
cd "$REPO" || exit 2

FAIL=0
MISS=0
pass() { printf '  [PASS] %s\n' "$1"; }
fail() { printf '  [FAIL] %s\n' "$1"; FAIL=$((FAIL+1)); }
warn() { printf '  [WARN] %s\n' "$1"; }

echo "=============================================="
echo " eOS 版本一致性检查（结构指纹 + 版本报告）"
echo "=============================================="
printf '目录 : %s\n' "$REPO"
printf 'HEAD : %s\n' "$(git log --oneline -1 2>/dev/null || echo '不是 git 仓库')"
printf '分支 : %s\n' "$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo '?')"
printf '脏   : %s 个改动\n' "$(git status --porcelain 2>/dev/null | wc -l)"
echo

# ─────────── 1. 版本报告（取代"批次提交名"判据）───────────
# 历史：V0.4 按 8 条提交信息当指纹，V0.5 换成 5 个批次（W0 / W1–W2 / W3 / W4 / 交付报告）。
# 每一次换版本都要改这 5 行，否则新版本必然报"缺 5 个提交"。
# V0.7 起提交风格改成 conventional commits（feat/fix/docs + 作用域），
# 那 5 个批次名**永远不会再出现** —— 判据恒红，而 check_all 的第 0 步靠它的
# 退出码决定要不要继续，于是整轮门禁一条都没跑，只留下一句"先同步"。
# 这是最坏的一种假红：它不长"检查失败"的样子，长"检查通过前一秒就退出了"的样子。
#
# 现在的判据只保留**版本无关**的两件事：
#   a) 仓库里有交付报告（发布流程的产物存在）
#   b) 报告不是比 HEAD 更新（防止"代码回退但文档还在"的错配）
# 批次齐全与否属于发布时的验收，不属于每次提交前的门禁。
echo "── 1. 版本报告 ──"
REL_DIR="$REPO/../docs/releases"
if compgen -G "$REL_DIR/V*.md" > /dev/null 2>&1; then
    REL_N=$(ls -1 "$REL_DIR"/V*.md 2>/dev/null | wc -l)
    REL_LAST=$(ls -1 "$REL_DIR"/V*.md 2>/dev/null | sort -V | tail -1)
    pass "交付报告 $(basename "$REL_LAST")（共 $REL_N 份）"
else
    warn "docs/releases 下没有交付报告 —— 发布前必须补，日常提交不拦"
fi

# 历史版本的批次指纹保留但不参与计数：换机器考古时能查，日常门禁不受它影响。
LEGACY=$(git log --format=%s -200 2>/dev/null | grep -cE '^(feat|docs|fix)\(v0\.4|^W[0-9]')
printf '  （参考：仓库里还有 %s 条早期批次提交；本版不以它们为准）\n' "${LEGACY:-0}"
echo

# ─────────── 2. 与远端的关系 ───────────
echo "── 2. 与远端的关系 ──"
printf '  本地记录的 origin/main : %s\n' "$(git rev-parse --short origin/main 2>/dev/null || echo none)"
FETCH_OK=0
if [ "$NO_NET" -eq 1 ]; then
    echo "  跳过联网比对（--no-net）：只判本地指纹"
elif command -v timeout >/dev/null 2>&1; then
    timeout 25 git fetch --quiet origin 2>/dev/null && FETCH_OK=1
else
    git fetch --quiet origin 2>/dev/null && FETCH_OK=1
fi
if [ "$FETCH_OK" -eq 1 ]; then
    printf '  远端可达 : 是（已 fetch）\n'
    LR=$(git rev-list --left-right --count HEAD...origin/main 2>/dev/null || echo "? ?")
    AHEAD=$(echo "$LR" | awk '{print $1}')
    BEHIND=$(echo "$LR" | awk '{print $2}')
    printf '  领先/落后 : %s / %s\n' "${AHEAD:-?}" "${BEHIND:-?}"
    if [ "${BEHIND:-1}" -eq 0 ]; then
        pass "本地已包含远端全部提交"
    else
        fail "本地落后远端 $BEHIND 个提交 —— 先 git merge --ff-only origin/main"
    fi
else
    warn "远端不可达（网络/TLS）：无法判断远端有无新提交，只看本地指纹"
fi
echo

# ─────────── 3. V0.5 结构指纹（能区分 V0.4 / V0.5）───────────
# 指纹取自两子系统的「契约点」：换掉任何一个，说明这一版的结构没落地。
echo "── 3. 结构指纹（V0.5）──"
[ -f kernel/kal/include/kal.h ] \
    && pass "kernel/kal/include/kal.h（KAL 契约 5 域）" \
    || fail "缺 kernel/kal/include/kal.h —— 这是 V0.4 的 osal 布局"
# 指纹要跟着实现走：V0.5 先把 KAL 实现搬进 rtos/<os>/kal/，后又按能力域拆成 5 个 TU。
# 只认 kal_port.c 是 V0.5 中途的形态，拆完就永远 FAIL —— 这种"过期的检查"比没有更糟：
# 它每天红一次，人就把整段判据当噪音忽略，真出问题时也看不见。
if [ -f kernel/rtos/freertos/kal/kal_caps.c ] && [ -f kernel/rtos/freertos/kal/kal_time.c ]; then
    pass "kernel/rtos/freertos/kal/kal_*.c（RTOS 实现随内核走，按能力域 5 个 TU）"
else
    fail "缺 kernel/rtos/freertos/kal/kal_*.c —— port 还没搬进 rtos/ 或未拆域"
fi
[ -f driver/hdi/include/version.h ] \
    && pass "driver/hdi/include/version.h（HDI 已独立成部件）" \
    || fail "缺 hdi/version.h —— HDI 还没从 hdf.h 拆出来"
[ -f driver/framework/core/device/device_registry.c ] \
    && pass "driver/framework/core/{device,driver,host}（框架按 OH 模块切）" \
    || fail "缺 framework/core/device/ —— core 还是单层"
[ -f driver/pal/include/driver_pal.h ] \
    && pass "driver/pal/include/driver_pal.h（PAL 成部件）" \
    || fail "缺 driver/pal —— PAL 还挂在 framework 下"
[ -f driver/adapter/osal/include/drv_osal.h ] \
    && pass "driver/adapter/osal/include/drv_osal.h（驱动侧 OSAL）" \
    || fail "缺 drv_osal.h —— 驱动仍直调 osal_*"
[ -f kernel/components/diag/include/diag.h ] \
    && pass "kernel/components/{diag,trace,cpup,backtrace}（内核内建件，r17 起）" \
    || fail "缺 kernel/components/ —— 还叫 kernel/ext/（D-V5-23 已定稿为 components）"
[ -d kernel/ext ] && fail "kernel/ext 仍存在（新旧并存）" || pass "kernel/ext 已移除"
[ -d kernel/osal ] && fail "kernel/osal 仍存在（新旧并存）" || pass "kernel/osal 已移除"
[ -d kernel/hdf ] && fail "kernel/hdf 仍存在（新旧并存）" || pass "kernel/hdf 已移除"
KD=$(ls kernel/*/bundle.json 2>/dev/null | wc -l)
[ "$KD" -ge 4 ] && pass "内核子系统 bundle: $KD 个（≥4）" || fail "内核子系统 bundle 只有 $KD 个"
DD=$(ls driver/*/bundle.json driver/*/*/bundle.json 2>/dev/null | wc -l)
[ "$DD" -ge 7 ] && pass "驱动子系统 bundle: $DD 个（≥7）" || fail "驱动子系统 bundle 只有 $DD 个"
PARTS=$(ls kernel/*/bundle.json kernel/*/*/bundle.json driver/*/bundle.json driver/*/*/bundle.json foundation/bundle.json 2>/dev/null | wc -l)
pass "部件级 bundle 合计: $PARTS 个"
echo

# ─────────── 4. 构建机制（声明 vs glob）───────────
echo "── 4. 构建机制 ──"
grep -q "EOS_COMPONENTS_FILE" CMakeLists.txt 2>/dev/null \
    && pass "CMakeLists 接 EOS_COMPONENTS_FILE" \
    || fail "CMakeLists 未接清单文件"
grep -qE '^set\(EOS_COMPONENTS ' CMakeLists.txt 2>/dev/null \
    && fail "旧开关 EOS_COMPONENTS 仍在（W2 未生效）" \
    || pass "旧开关 EOS_COMPONENTS 已删除"
grep -q "GLOB COMP_SOURCES_ALL" CMakeLists.txt 2>/dev/null \
    && fail "组件源文件仍在 glob 全收" \
    || pass "组件源文件不再 glob"
echo

# ─────────── 5. 脚本自检（真跑一遍）───────────
echo "── 5. 工具自检 ──"
# 显式指向全量基线清单（V0.9：默认 config/project.yaml 是 TUI 可改的载体，
# 使用者裁掉组件后默认闭包不再是 6 个 —— 门禁判据必须锚在不可变基线上）
if OUT=$(python3 tools/resolve_components.py --config config/components.yaml --check --board host 2>&1); then
    echo "$OUT" | grep -q "闭包 6 个组件" \
        && pass "resolve 闭包 = 6 个组件" \
        || fail "闭包不是 6 个（V0.3 是 3 个）：$(echo "$OUT" | tail -1)"
else
    fail "resolve --check 失败：$(echo "$OUT" | tail -2 | tr '\n' ' ')"
fi
python3 tools/check_deps.py >/tmp/_vs_deps 2>&1 \
    && pass "check_deps：无违规（扫描 $(sed -nE 's/.*扫描 ([0-9]+) 个文件.*/\1/p' /tmp/_vs_deps | tail -1) 个文件）" \
    || { fail "check_deps 有违规"; sed 's/^/         /' /tmp/_vs_deps | head -5; }
python3 tools/gen_board.py --selftest >/dev/null 2>&1 \
    && pass "gen_board --selftest" \
    || fail "gen_board --selftest 失败"
if [ -f board/gen/board_devices.c ] && grep -q "hdf_host_register" board/gen/board_devices.c; then
    pass "板级生成物含 host 表"
else
    warn "board/gen 未生成或仍是旧版（跑一次 python3 tools/gen_board.py --board host）"
fi
rm -f /tmp/_vs_deps
echo

# ─────────── 结论 ───────────
echo "=============================================="
if [ "$FAIL" -eq 0 ]; then
    echo " 结论：结构指纹全对、版本报告存在 —— 可以跑构建验证"
    echo "       下一步：bash tools/check_all.sh"
    echo "=============================================="
    exit 0
else
    echo " 结论：结构指纹有 $FAIL 项不符 —— 这不是预期的工作区结构"
    echo "       先确认 HEAD 是否含本版全部改动，再跑构建"
    echo "=============================================="
    exit 1
fi
