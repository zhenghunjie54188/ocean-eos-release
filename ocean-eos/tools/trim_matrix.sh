#!/usr/bin/env bash
# trim_matrix.sh —— 按 07 §7.6.2 的顺序逐档裁剪并出实测 delta
#
# 为什么要有这个脚本（V0.3 W2）：
#   07 §7.6.2 那张表的"预估量级"列是**估算**，报告要求裁完变成实测。手敲 5 次
#   configure + build + size 的结果不可比：开关顺序、构建目录、是否复用缓存只要差一点，
#   delta 就不是"这个开关省了多少"，而是"两次环境差多少"。所以把顺序写死在脚本里。
#
# 档位是**累积**的：第 N 档 = 前面所有档的开关 + 本档新增。这与 07 §7.6.2
# "自上而下按顺序裁"一致——单档独立测看起来更干净，但 net 被去掉之后 lwIP 池参数
# 就没有意义了，独立测会得出"池参数省 0 B"这种假结论。
#
# 量尺口径（07 §7.6.3）：只认 ARM ELF。native 含 host libc/pthread/lwIP，
# 与 96 KB 软上限不是一回事，本脚本不做 native 测量。
#
# 用法：
#   bash tools/trim_matrix.sh                    # 跑全部档位（约 6 次 ARM 构建）
#   bash tools/trim_matrix.sh --stage s2-no-net  # 只跑某一档（调试用）
#   bash tools/trim_matrix.sh --jobs 4
#
# 产出：
#   build/trim/<tag>/eos_app.elf     每档独立的构建目录（互不污染缓存）
#   build/size-history.csv           由 size_budget.py 追加，带 tag 列
#   build/size-trim.csv              本脚本的汇总表（档位、RAM、FLASH、delta）
#
# 退出码：0 全部构建成功；1 有档位构建失败（通常是 R4：隐藏耦合）；2 缺工具链。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

JOBS=$(nproc 2>/dev/null || echo 4)
ONLY=""
while [ $# -gt 0 ]; do
    case "$1" in
        --stage) shift; ONLY=${1:-} ;;
        --jobs)  shift; JOBS=${1:-4} ;;
        -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
        *) echo "未知参数：$1（可用：--stage <tag> | --jobs <n>）" >&2; exit 2 ;;
    esac
    shift
done

PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python

# ── 工具链：缺了必须报错，不能静默降级到 native ──
# 这与 exam.sh P8 同一条原则：没有同口径的数字时，宁可红，也不要给一个"看着像数字"的东西。
for t in arm-none-eabi-gcc arm-none-eabi-size cmake ninja; do
    command -v "$t" >/dev/null 2>&1 || {
        echo "缺 $t：裁剪必须用 ARM 目标量（07 §7.6.3），装好再跑。" >&2
        echo "  Ubuntu: sudo apt install gcc-arm-none-eabi ninja-build" >&2
        exit 2
    }
done

# ── 档位表（累积，与 07 §7.6.2 一一对应）──
# tag|新增开关|说明
# V0.4 W2：选配不再用 -DEOS_COMPONENTS 缓存变量，改指清单文件。
# 清单放 config/trim/ 下，档位与 07 §7.6.2 一一对应，动手前先看那份表。
STAGES=(
"base|--none--|全量基线（V0.2 交付状态）"
"s1-lwip-pool|-DEOS_LWIP_POOL=small|档1 lwIP 池参数（子选项 V0.2 已全关，故改为池）"
"s2-no-net|-DEOS_LWIP_POOL=small -DEOS_COMPONENTS_FILE=config/components-no-net.yaml|档2 组件 net 整个不选"
"s3-no-fs-ota|-DEOS_LWIP_POOL=small -DEOS_COMPONENTS_FILE=config/components-s3.yaml|档3 fs / ota 不选"
"s4-hdf-gpio-i2c|-DEOS_LWIP_POOL=small -DEOS_COMPONENTS_FILE=config/components-s3.yaml -DEOS_HDF_CLASSES=gpio,i2c|档4 HDF 只留板上用到的两类（uart/spi/pwm/adc 不编）"
"s5-min|-DEOS_LWIP_POOL=small -DEOS_COMPONENTS_FILE=config/components-min.yaml -DEOS_HDF_CLASSES=gpio,i2c -DEOS_LOG_RING_DEPTH=8 -DEOS_KV_MAX_ENTRIES=4|档5 log 环 / kv 槽位 + 收口到 min 组合"
)

BUILD_ROOT=build/trim
mkdir -p "$BUILD_ROOT" build

CSV=build/size-trim.csv
if [ -z "$ONLY" ]; then
    echo "tag,ram,flash,text,data,bss,d_ram,d_flash,note" > "$CSV"
fi

# 从 size_budget 的输出里取数（与 exam.sh 的 ram_of_log 同一写法，避免两套解析）
field_of() { sed -nE "s/^  $2[[:space:]]+([0-9]+) B.*/\1/p" "$1" | tail -1; }
detail_of() { sed -nE 's/^  明细[[:space:]]+text=([0-9]+)[[:space:]]+data=([0-9]+)[[:space:]]+bss=([0-9]+).*/\1 \2 \3/p' "$1" | tail -1; }

PREV_RAM=0
PREV_FLASH=0
FAILED=0
RUN=0

printf '\n\033[1m== 逐档裁剪实测（ARM，累计开关）==\033[0m\n'
printf '%-14s %10s %10s %10s %8s  %s\n' 档位 RAM FLASH ΔRAM ΔFLASH 说明
printf '%.0s─' {1..86}; echo

for row in "${STAGES[@]}"; do
    IFS='|' read -r tag flags note <<< "$row"
    [ -n "$ONLY" ] && [ "$tag" != "$ONLY" ] && continue

    RUN=$((RUN + 1))
    dir="$BUILD_ROOT/$tag"
    log="$dir/build.log"
    mkdir -p "$dir"

    extra=()
    [ "$flags" != "--none--" ] && read -r -a extra <<< "$flags"

    echo "  [$tag] 配置 + 构建（$note）"
    if ! cmake -S . -B "$dir" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi.cmake \
            -DCMAKE_BUILD_TYPE=Debug \
            -DOS_TARGET=freertos -DBOARD=stm32f4ve-devebox \
            "${extra[@]}" > "$log" 2>&1; then
        echo "   ❌ 配置失败（见 $log）"
        grep -E "error|Error|FATAL" -A3 "$log" | head -15 | sed 's/^/      /'
        FAILED=1
        continue
    fi
    if ! cmake --build "$dir" -j "$JOBS" >> "$log" 2>&1; then
        echo "   ❌ 构建失败（见 $log）——多为 R4 隐藏耦合，需上报"
        grep -E "error:|undefined reference" -A3 "$log" | head -15 | sed 's/^/      /'
        FAILED=1
        continue
    fi

    elf="$dir/eos_app.elf"
    if [ ! -f "$elf" ]; then
        echo "   ❌ 没产出 $elf（命名与 P8 的约定不一致，先修 CMake）"
        FAILED=1
        continue
    fi

    # size_budget 超预算返回 1：这正是"裁剪前超了"的正常状态，不算脚本失败
    "$PY" tools/size_budget.py --elf "$elf" --target freertos --tag "$tag" \
        > "$dir/size.log" 2>&1
    ram=$(field_of "$dir/size.log" RAM)
    flash=$(field_of "$dir/size.log" FLASH)
    read -r text data bss <<< "$(detail_of "$dir/size.log")"

    if [ -z "${ram:-}" ]; then
        echo "   ❌ 解析不到体积数字（见 $dir/size.log）"
        FAILED=1
        continue
    fi

    if [ "$PREV_RAM" -gt 0 ]; then
        d_ram=$((ram - PREV_RAM)); d_flash=$((flash - PREV_FLASH))
    else
        d_ram=0; d_flash=0            # base 档没有"上一档"
    fi

    sign() { [ "$1" -gt 0 ] && echo "+$1" || echo "$1"; }
    printf '%-14s %10s %10s %10s %8s  %s\n' \
        "$tag" "$ram" "$flash" "$(sign "$d_ram")" "$(sign "$d_flash")" "$note"
    echo "$tag,$ram,$flash,${text:-},${data:-},${bss:-},$d_ram,$d_flash,\"$note\"" >> "$CSV"

    PREV_RAM=$ram
    PREV_FLASH=$flash

    # base 与 s1 额外量一遍"组件级体积"（gc-sections 之前）：ELF 里 delta=0 不代表
    # 组件没体积，而是它们没进最终固件。组件级数字才是 07 §7.6.2"预估量级"的同口径实测。
    if [ "$tag" = "base" ] || [ "$tag" = "s1-lwip-pool" ]; then
        echo ""
        "$PY" tools/component_size.py --dir "$dir"
    fi
done

if [ "$RUN" -eq 0 ]; then
    echo "没有匹配的档位：$ONLY（可选：$(printf '%s ' "${STAGES[@]%%|*}")）" >&2
    exit 2
fi

printf '%.0s─' {1..86}; echo
if [ "$FAILED" -ne 0 ]; then
    echo "有档位构建失败：结论不完整，不得据此定终值（R4）" >&2
    exit 1
fi

echo "汇总：$CSV"
echo "逐次记录：build/size-history.csv（带 tag 列）"
echo "注意：Δ 是**相对上一档**的增量，不是相对 base——累积顺序已按 07 §7.6.2 固定。"
echo "如果档 1–4 的 ELF delta 是 0：那是 gc-sections 把 demo 没引用的组件整段裁掉了，"
echo "不是组件没体积。看上方 base / s1 的组件级表（对象文件，不受 gc-sections 影响）。"
exit 0
