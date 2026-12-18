#!/usr/bin/env bash
#
# pull_and_verify.sh —— 一条命令：拉代码 → 校验到位 → 跑验收 → 出摘要
#
# 为什么单独一个脚本：VM 上手动敲"pull + 判断有没有拉到 + 再跑验收"很容易断在
# 中间（`&&` 链一断，后面的命令跑在错的目录里，报错还跟真正原因无关）。
# 这里把三件事串起来，并且**先确认代码特征再跑**，避免在旧代码上得出"全绿"。
#
# 用法：
#   bash pull_and_verify.sh                  # 拉取 + 跑验收（跳过仿真器）
#   bash pull_and_verify.sh --full           # 连 QEMU / Renode 一起试
#   bash pull_and_verify.sh --allow-stale    # 拉取失败也继续跑（结果会标 STALE）
#   bash pull_and_verify.sh --only-size      # 只跑到 S3（快，~2 分钟）
#
# 退出码：0 验收全绿；1 有失败；2 环境/代码没到位。

set -uo pipefail

REPO="${REPO:-$HOME/OCEAN_eOS}"
SRC="$REPO/ocean-eos"
OUTDIR="${OUTDIR:-$HOME/eos-verify}"
MARKER="$SRC/driver/adapter/osal/kal/README.md"     # V0.5 末轮标志：kal 后端已改为内联
OLD_C="$SRC/driver/adapter/osal/kal/drv_osal_kal.c"

MODE="--no-boot"
ALLOW_STALE=0
ONLY_SIZE=0
for a in "$@"; do
    case "$a" in
        --full)        MODE="" ;;
        --allow-stale) ALLOW_STALE=1 ;;
        --only-size)   ONLY_SIZE=1 ;;
        -h|--help)     sed -n '2,22p' "$0"; exit 0 ;;
        *) echo "未知参数：$a" >&2; exit 2 ;;
    esac
done

mkdir -p "$OUTDIR" || exit 2
log() { printf '\n\033[1m=== %s ===\033[0m\n' "$*"; }

# ─────────── 0. 环境预检 ───────────
log "0. 环境预检"
miss=0
for t in cmake ninja python3 gcc arm-none-eabi-gcc arm-none-eabi-size; do
    if command -v "$t" >/dev/null 2>&1; then
        printf '  ✅ %-22s %s\n' "$t" "$("$t" --version 2>/dev/null | head -1 | cut -c1-48)"
    else
        printf '  ❌ %-22s 缺失\n' "$t"; miss=1
    fi
done
if [ "$miss" -eq 1 ]; then
    echo
    echo "缺依赖，先装："
    echo "  sudo apt install -y build-essential cmake ninja-build python3 python3-yaml \\"
    echo "                      gcc-arm-none-eabi binutils-arm-none-eabi"
    [ "$ALLOW_STALE" -eq 1 ] || exit 2
fi

# ─────────── 1. 拉代码（重试 + TLS 参数）───────────
log "1. git pull"
cd "$REPO" 2>/dev/null || { echo "找不到仓库：$REPO（用 REPO=/path bash $0 指定）"; exit 2; }

# GnuTLS -54 通常是分段/MTU 或代理抖动导致的读中断，这两项能解决大部分
git config --global http.version HTTP/1.1
git config --global http.postBuffer 524288000
git config --global http.lowSpeedLimit 0
git config --global http.lowSpeedTime 999999

PULLED=0
for i in 1 2 3 4 5; do
    if git pull --ff-only 2>&1 | sed 's/^/  /'; then PULLED=1; break; fi
    echo "  第 $i 次失败，3 秒后重试…"; sleep 3
done
echo "  当前 HEAD：$(git log --oneline -1)"
[ "$PULLED" -eq 1 ] || echo "  ⚠ 拉取未成功（网络/TLS）。若是本地还没 push，先在 Windows 侧 push。"

# ─────────── 2. 代码到位判定（看特征，不只看 log）───────────
log "2. 代码到位判定"
STALE=0
if [ -f "$MARKER" ] && [ ! -f "$OLD_C" ]; then
    echo "  ✅ kal 后端已是内联版（$MARKER 在，drv_osal_kal.c 已删）"
else
    STALE=1
    echo "  ❌ 仍是旧代码：$( [ -f "$OLD_C" ] && echo 'drv_osal_kal.c 还在' || echo '缺 kal/README.md' )"
    echo "     这份代码跑出来的结论对你没用（会重复上一轮的问题）。"
    if [ "$ALLOW_STALE" -eq 0 ]; then
        echo
        echo "  三条路："
        echo "    ① 重试：bash $0"
        echo "    ② 换镜像：git -c url.\"https://ghfast.top/https://github.com/\".insteadOf=\"https://github.com/\" pull --ff-only"
        echo "    ③ 确认远端有没有：git ls-remote origin main   （没有就是还没 push）"
        echo "    ④ 就是要用旧代码跑：bash $0 --allow-stale"
        exit 2
    fi
fi

# ─────────── 3. 跑验收 ───────────
log "3. 验收（$([ -n "$MODE" ] && echo '跳过仿真器' || echo '含 QEMU/Renode')）"
cd "$SRC" || { echo "找不到源码目录：$SRC"; exit 2; }
[ -x tools/verify_all.sh ] || { echo "缺 tools/verify_all.sh —— 目录不对或代码太旧"; exit 2; }

OUT="$OUTDIR/result-$(date +%H%M%S).md"
LOG="$OUTDIR/console-$(date +%H%M%S).log"

if [ "$ONLY_SIZE" -eq 1 ]; then
    # 只跑静态 + 体积。必须传 --only：只靠 grep 过滤显示是不够的 ——
    # S2 那四个 preset（native / asan / min / freertos_posix）照样会各编一遍，
    # 实测要 6 分钟，而不是注释里写的 2 分钟。
    ./tools/verify_all.sh $MODE --only S1,S3 --out "$OUT" 2>&1 | tee "$LOG" | \
        grep -E "══ S1|══ S3|结论：|❌|✅|FLASH=|分项|对比：|Δ\(bytes\)|符号" | head -60
    RC=${PIPESTATUS[0]}
else
    ./tools/verify_all.sh $MODE --out "$OUT" 2>&1 | tee "$LOG"
    RC=${PIPESTATUS[0]}
fi

# ─────────── 4. 摘要 ───────────
log "4. 摘要"
[ "$STALE" -eq 1 ] && echo "  ⚠ 本次跑的是 STALE 代码，结论不可用于验收"

echo
echo "── 体积 ──"
grep -E "分项|对比|与重构基线差" "$LOG" | sed 's/^ *//;s/^│ //' | sed 's/^/  /'

echo
echo "── 隐式声明（应为 0 行；有就是原型又漏了）──"
# 注：--only-size 只跑 S1+S3，不编 native，所以这里没有内容属正常；--full 才检查得到
n_imp=$(grep -c "implicit declaration" "$LOG" || true)
echo "  $n_imp 行"
[ "$n_imp" -gt 0 ] && grep -m3 "implicit declaration" "$LOG" | sed 's/^/  /'

echo
echo "── 用例 ──"
grep -E "tests passed, [0-9]+ tests failed" "$LOG" | sed 's/^ *//;s/^│ //' | sed 's/^/  /'

echo
echo "── 结论行 ──"
grep -E "结果：[0-9]+ 通过|结论：" "$LOG" | tail -3 | sed 's/^ *//;s/^│ //' | sed 's/^/  /'

echo
echo "  报告：$OUT"
echo "  日志：$LOG"

# S3a 单独点出来：这是当前唯一的判据焦点
echo
s3=$(grep -E "S3a" "$LOG" | tail -1 | sed 's/^│ *//')
[ -n "$s3" ] && echo "  S3a → $s3"

exit "$RC"
