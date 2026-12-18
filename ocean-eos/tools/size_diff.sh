#!/usr/bin/env bash
#
# size_diff.sh —— 两个 ELF 的符号级体积对比（回答"多出来的 N 字节是什么"）
#
# 为什么需要它：
#   V0.5 的验收线是"重构后与 V0.4 基线差 ≤ 64 B"。实测 RAM 一字不差、FLASH 多了 920 B。
#   光看总数只能猜（"大概是新加的 X 吧"），而猜出来的结论不能写进交付报告。
#   这个脚本把 V0.4 的 ELF 现场重建出来，逐个符号对齐，给出"谁变大了、谁是新来的"。
#
# 用法：
#   tools/size_diff.sh                          # 自动重建 base=15ddd66（V0.5 动工前）并对比当前树
#   tools/size_diff.sh --base 0b4c6bb           # 指定基线提交
#   tools/size_diff.sh --current build/freertos/eos_app.elf --base-elf /tmp/old.elf
#   tools/size_diff.sh --top 30                 # 显示前 30 条（默认 20）
#   tools/size_diff.sh --keep                   # 保留临时 worktree 供手工查看
#
# 输出：
#   ① 两边的 size 三列（text/data/bss）与 RAM/FLASH 口径
#   ② 符号级差异：新增 / 消失 / 变大 / 变小，按 |Δ| 排序
#
# 退出码：0 比对完成（不代表达标）；2 环境缺东西或构建失败。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

BASE_REF="15ddd66"          # V0.5 动工前最后一个提交（V0.4.0.1 + 提案 r13）
BASE_ELF=""
CUR_ELF="build/freertos/eos_app.elf"
TOP=20
KEEP=0
WT=""
CACHE=${EOS_BASE_CACHE:-build/verify-base}

while [ $# -gt 0 ]; do
    case "$1" in
        --base)       BASE_REF="${2:-}"; shift 2 ;;
        --base-elf)   BASE_ELF="${2:-}"; BASE_REF=""; shift 2 ;;
        --current)    CUR_ELF="${2:-}"; shift 2 ;;
        --top)        TOP="${2:-20}"; shift 2 ;;
        --keep)       KEEP=1; shift ;;
        --cache)      CACHE="${2:-build/verify-base}"; shift 2 ;;
        -h|--help)    sed -n '2,26p' "$0"; exit 0 ;;
        *) echo "未知参数：$1" >&2; exit 2 ;;
    esac
done

command -v arm-none-eabi-size >/dev/null 2>&1 || { echo "[diff] 缺 arm-none-eabi-size"; exit 2; }
command -v arm-none-eabi-nm   >/dev/null 2>&1 || { echo "[diff] 缺 arm-none-eabi-nm";   exit 2; }

cleanup() {
    if [ -n "$WT" ] && [ "$KEEP" -eq 0 ]; then
        git worktree remove --force "$WT" >/dev/null 2>&1 || rm -rf "$WT"
    fi
}
trap cleanup EXIT

# ── 1. 拿到基线 ELF（优先用缓存：同一提交不必重建第二次）──
CACHED_ELF="$CACHE/eos_app.elf"
CACHED_REV="$CACHE/BASE_REF"
if [ -z "$BASE_ELF" ] && [ -n "$BASE_REF" ] && [ -f "$CACHED_ELF" ] \
   && [ "$(cat "$CACHED_REV" 2>/dev/null)" = "$BASE_REF" ]; then
    BASE_ELF="$CACHED_ELF"
    echo "[diff] 复用缓存的基线 ELF：$BASE_ELF（--base $BASE_REF）"
fi

if [ -z "$BASE_ELF" ]; then
    [ -n "$BASE_REF" ] || { echo "[diff] 需要 --base 或 --base-elf"; exit 2; }
    WT="${TMPDIR:-/tmp}/eos-base-$(echo "$BASE_REF" | tr -cd '[:alnum:]')"
    rm -rf "$WT"
    echo "[diff] 重建基线 ELF：git worktree add $WT $BASE_REF"
    if ! git worktree add --detach "$WT" "$BASE_REF" >/tmp/eos_wt.log 2>&1; then
        echo "[diff] worktree 创建失败："; tail -5 /tmp/eos_wt.log; exit 2
    fi
    # worktree 里 submodule 是空的（git 只写 gitlink，不拉内容）。
    # FreeRTOS 就在 third_party/freertos 下 —— 不处理的话基线构建必然失败，
    # 而这条路径存在的唯一意义就是"拿到基线 ELF"，失败一次就白跑。
    # 优先软链（VM 上秒完成），软链不可用再退回拷贝。
    if [ -d "$ROOT/third_party" ]; then
        for sub in "$WT/ocean-eos/third_party" "$WT/third_party"; do
            [ -d "$sub" ] || continue
            rm -rf "$sub"
            if ! ln -s "$ROOT/third_party" "$sub" 2>/dev/null; then
                cp -r "$ROOT/third_party" "$sub"
            fi
            echo "[diff] third_party 已接入基线树：$sub"
            break
        done
    fi

    echo "[diff] 配置 + 构建（V0.4 的树，preset freertos）"
    if ! ( cd "$WT/ocean-eos" 2>/dev/null || cd "$WT" ; \
           cmake --preset freertos >/tmp/eos_base_cfg.log 2>&1 && \
           cmake --build build/freertos -j"$(nproc 2>/dev/null || echo 4)" >/tmp/eos_base_build.log 2>&1 ); then
        echo "[diff] 基线构建失败：见 /tmp/eos_base_cfg.log / /tmp/eos_base_build.log"
        tail -8 /tmp/eos_base_build.log 2>/dev/null
        exit 2
    fi
    BASE_ELF=$(find "$WT" -name 'eos_app.elf' | head -1)
    [ -n "$BASE_ELF" ] || { echo "[diff] 基线没产出 eos_app.elf"; exit 2; }
    # 落缓存：下次同一 --base 直接复用（worktree 仍按 KEEP 决定是否保留）
    if mkdir -p "$CACHE" 2>/dev/null && cp -f "$BASE_ELF" "$CACHED_ELF" 2>/dev/null; then
        printf '%s\n' "$BASE_REF" > "$CACHED_REV"
        echo "[diff] 基线 ELF 已缓存：$CACHED_ELF"
    fi
fi

if [ ! -f "$CUR_ELF" ]; then
    echo "[diff] 当前 ELF 不存在：$CUR_ELF"
    echo "       先构建：cmake --preset freertos && cmake --build build/freertos -j"
    exit 2
fi

# ── 2. 总量 ──
sizes() {   # echo "text data bss RAM FLASH"
    local out t d b
    out=$(arm-none-eabi-size "$1" | tail -1)
    t=$(echo "$out" | awk '{print $1}'); d=$(echo "$out" | awk '{print $2}'); b=$(echo "$out" | awk '{print $3}')
    echo "$t $d $b $((d+b)) $((t+d))"
}

echo
echo "================ 基线 vs 当前 ================"
printf '%-8s %-26s %8s %6s %8s %8s %8s\n' "版本" "ELF" "text" "data" "bss" "RAM" "FLASH"
for pair in "BASE:$BASE_ELF" "CUR:$CUR_ELF"; do
    tag=${pair%%:*}; elf=${pair#*:}
    read -r t d b ram flash <<<"$(sizes "$elf")"
    printf '%-8s %-26s %8s %6s %8s %8s %8s\n' "$tag" "$(basename "$(dirname "$elf")")" "$t" "$d" "$b" "$ram" "$flash"
    eval "${tag}_T=$t; ${tag}_D=$d; ${tag}_B=$b; ${tag}_RAM=$ram; ${tag}_FLASH=$flash"
done
echo "---------------------------------------------------------------"
printf '差值：RAM %+d   FLASH %+d   （text %+d / data %+d / bss %+d）\n' \
       "$((CUR_RAM-BASE_RAM))" "$((CUR_FLASH-BASE_FLASH))" \
       "$((CUR_T-BASE_T))" "$((CUR_D-BASE_D))" "$((CUR_B-BASE_B))"

# ── 3. 符号级差异 ──
dump_syms() {   # 输出 "name total_size"
    # 同名**累加**而不是覆盖：拆 TU 后最常见的体积问题是"同一个 static 函数被两个 TU 各收一份"，
    # nm 会输出两行同名符号。覆盖式记账会让这种重复彻底隐形 —— 累加则表现为"这个符号变大了"。
    arm-none-eabi-nm --print-size --size-sort --radix=d "$1" 2>/dev/null \
        | awk 'NF>=4 && $2 ~ /^[0-9]+$/ { print $4, $2 }' \
        | awk '{ s[$1] += $2 } END { for (k in s) printf "%s %d\n", k, s[k] }'
}

dump_syms "$BASE_ELF" > /tmp/eos_base_syms.txt
dump_syms "$CUR_ELF"  > /tmp/eos_cur_syms.txt

# 明细表：abs_delta 	 delta 	 old 	 new 	 name
awk '
    NR==FNR { b[$1] = $2 + 0; next }
    { c[$1] = $2 + 0 }
    END {
        for (k in c) {
            o = (k in b) ? b[k] : 0
            d = c[k] - o
            if (d != 0) { a = (d < 0) ? -d : d; printf "%d\t%d\t%d\t%d\t%s\n", a, d, o, c[k], k }
        }
        for (k in b) if (!(k in c)) printf "%d\t%d\t%d\t%d\t%s\n", b[k], -b[k], b[k], 0, k
    }' /tmp/eos_base_syms.txt /tmp/eos_cur_syms.txt > /tmp/eos_symdiff.txt

echo
echo "================ 分类汇总 ================"
awk -F'\t' -v FLASH_D="$((CUR_FLASH-BASE_FLASH))" '
    { d=$2+0; o=$3+0; n=$4+0
      if (o == 0)                 { add += d;  nadd++ }
      else if (n == 0)            { del += d;  ndel++ }
      else if (d > 0)             { grow += d; ngrow++ }
      else                        { shrink += d; ns++ } }
    END {
      printf "  新增符号   %3d 个   %+7d B\n", nadd, add
      printf "  消失符号   %3d 个   %+7d B\n", ndel, del
      printf "  变大       %3d 个   %+7d B\n", ngrow, grow
      printf "  变小       %3d 个   %+7d B\n", ns, shrink
      printf "  ─────────────────────────\n"
      printf "  符号合计         %+7d B\n", add + del + grow + shrink
      printf "  未归属           %+7d B   （对齐填充 / 匿名常量池 / 无符号段）\n", \
             (FLASH_D - (add + del + grow + shrink))
    }' /tmp/eos_symdiff.txt

echo
echo "================ 符号级差异（按 |Δ| 排序，取前 $TOP）================"
sort -k1,1nr /tmp/eos_symdiff.txt | head -"$TOP" \
    | awk -F'\t' 'BEGIN{printf "%10s %8s %8s  %s\n", "Δ(bytes)", "old", "new", "符号"}
                   {printf "%10d %8d %8d  %s\n", $2, $3, $4, $5}'

echo
echo "判读："
echo "  · 新增/变大的符号若都能对上 V0.5 的新行为（Host 注册回滚、发布策略、drv_* 映射、arch_irq）"
echo "    → 这是新增行为的成本，不是漏收 —— 应记录基线变更，别删真实逻辑去凑数字。"
echo "  · 若出现同一个 static 名在两处（表现为该名 old 与 new 都非 0 且 new ≈ 2×old）"
echo "    → 是重复收录，按符号名修 TU 边界。"
echo "  · 全量明细：/tmp/eos_symdiff.txt（每行：abs|Δ|old|new|name）"
[ "$KEEP" -eq 1 ] && [ -n "$WT" ] && echo "临时 worktree 保留在：$WT"
exit 0
