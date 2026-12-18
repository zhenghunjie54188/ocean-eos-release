#!/usr/bin/env bash
# subsys_matrix.sh —— V7-4：四种子系统裁剪组合「配置 + 构建 + 跑用例」
#
# 为什么单独一个脚本，而不是塞进 trim_matrix.sh：
#   trim_matrix 回答的是"裁掉之后体积小多少"（ARM ELF、累积档位、delta）；
#   这个脚本回答的是"裁掉之后还能不能编、能不能跑"（native、独立目录、ctest）。
#   两个问题的量尺不同：一个看 size 输出，一个看退出码。混在一起会让
#   "体积没变"和"构建失败"都变成同一行红字。
#
# 为什么必须是独立构建目录：
#   四档的 EOS_SUBSYSTEMS / EOS_COMPONENTS_FILE 不同，共用一个目录时 CMake 缓存
#   会留下上一档的宏定义，测出来的是"混合档"——这类误差不会报错，只会静默给出
#   一个看起来通过的结论。
#
# 档位顺序是**递增**的（每档比上一档多开一个集），所以任一档失败时，
# 失败原因基本就落在"这一个集"上，不用再二分。
#
# 用法：
#   bash tools/subsys_matrix.sh                 # 跑全部四档
#   bash tools/subsys_matrix.sh --stage min     # 只跑一档
#   bash tools/subsys_matrix.sh --no-test       # 只配置 + 构建，不跑用例
#
# 退出码：0 四档全过；1 有档位失败；2 缺 cmake / python。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 2

JOBS=$(nproc 2>/dev/null || echo 4)
ONLY=""
RUN_TEST=1
while [ $# -gt 0 ]; do
    case "$1" in
        --stage)   shift; ONLY=${1:-} ;;
        --jobs)    shift; JOBS=${1:-4} ;;
        --no-test) RUN_TEST=0 ;;
        -h|--help) sed -n '2,26p' "$0"; exit 0 ;;
        *) echo "未知参数：$1（可用：--stage <tag> | --jobs <n> | --no-test）" >&2; exit 2 ;;
    esac
    shift
done

PY=${PYTHON:-python3}
command -v "$PY" >/dev/null 2>&1 || PY=python
command -v cmake >/dev/null 2>&1 || { echo "缺 cmake" >&2; exit 2; }

# ── 档位表 ──
# tag|EOS_SUBSYSTEMS|EOS_COMPONENTS_FILE|EOS_APP_DEMO|说明
#
# min  : 只有核心底座。组件只留 kv（走 HDI 直连，不经 devmgr）+ log（用 task，
#        task.c 已归 core-base）。demo 关掉 —— 它要 sensor / fs / 设备角色，
#        那些不在这一档的能力面里。
# std  : 打开 runtime（timer / config / event），组件不变。
# net  : 打开 hardware（devmgr / devio / net_abst）与组件 net。
# full : 四集全开 + 全量组件 + demo。
STAGES=(
"min|core-base|config/components-min.yaml|OFF|最小：仅核心底座（samgr / ipc / base + task）"
"std|core-base,runtime|config/components-min.yaml|OFF|标准：+ 基础运行（timer / config / event）"
"net|core-base,runtime,hardware|config/components-s3.yaml|OFF|联网：+ 硬件服务（devmgr / devio / net）"
"full|all|config/components.yaml|ON|全量：四集全开 + 全量组件 + demo"
)

BUILD_ROOT=build/subsys
mkdir -p "$BUILD_ROOT"

FAILED=0
RUN=0

printf '\n\033[1m== 子系统裁剪四组合（native，配置 + 构建 + 用例）==\033[0m\n'

for row in "${STAGES[@]}"; do
    IFS='|' read -r tag subs comps demo note <<< "$row"
    [ -n "$ONLY" ] && [ "$tag" != "$ONLY" ] && continue

    RUN=$((RUN + 1))
    dir="$BUILD_ROOT/$tag"
    log="$dir/build.log"
    rm -rf "$dir"
    mkdir -p "$dir"

    printf '\n\033[1m── 档 %s：%s\033[0m\n' "$tag" "$note"
    echo "   子系统=$subs  组件=$comps  demo=$demo"

    if ! cmake -S . -B "$dir" -G Ninja \
            -DOS_TARGET=native -DBOARD=host -DCMAKE_BUILD_TYPE=Debug \
            -DEOS_SUBSYSTEMS="$subs" \
            -DEOS_COMPONENTS_FILE="$comps" \
            -DEOS_APP_DEMO="$demo" > "$log" 2>&1; then
        echo "   ❌ 配置失败（见 $log）"
        grep -E "error|Error|FATAL|✘" -A3 "$log" | head -20 | sed 's/^/      /'
        FAILED=1
        continue
    fi

    if ! cmake --build "$dir" -j "$JOBS" >> "$log" 2>&1; then
        echo "   ❌ 构建失败（见 $log）——多为隐藏耦合"
        grep -E "error:|undefined reference" -A3 "$log" | head -20 | sed 's/^/      /'
        FAILED=1
        continue
    fi

    # 有效源文件数：这是"真的少编了"的硬证据，不是"看起来没调用"
    n_src=$(sed -n 's/^set(EOS_FND_SOURCES "\(.*\)")$/\1/p' "$dir/gen/subsystems.cmake" \
            | tr ';' '\n' | grep -c '\.c$' || true)
    echo "   ✔ 构建通过（foundation 源文件 $n_src 个）"

    if [ "$RUN_TEST" -eq 1 ]; then
        if ctest --test-dir "$dir" --output-on-failure >> "$log" 2>&1; then
            n_test=$(grep -cE "Test +#[0-9]+" "$log" 2>/dev/null || echo 0)
            echo "   ✔ 用例全通过（$n_test 个）"
        else
            echo "   ❌ 用例失败（见 $log）"
            grep -E "Failed|FAILED|\*\*\*" -A2 "$log" | head -20 | sed 's/^/      /'
            FAILED=1
        fi
    fi
done

if [ "$RUN" -eq 0 ]; then
    echo "没有匹配的档位：$ONLY（可选：${STAGES[*]%%|*}）" >&2
    exit 2
fi

printf '\n'
if [ "$FAILED" -ne 0 ]; then
    echo "有档位失败：V7-4 不成立，不得据此宣布可裁剪。" >&2
    exit 1
fi

echo "四档全部配置 + 构建通过。构建目录：$BUILD_ROOT/<tag>"
echo "注意：本脚本只证明「能编能跑」。体积终值仍由 trim_matrix.sh（ARM ELF）给出。"
exit 0
