#!/usr/bin/env bash
#
# run_renode.sh —— Renode 冒烟：回答和 run_qemu.sh 同一个问题「这个 ELF 能不能被执行」
#
# 为什么需要两条通道：
#   Ubuntu 22.04 的 QEMU 6.2 没有 STM32F4 的 SoC 模型（olimex-stm32-h405 要 QEMU ≥7.1），
#   而 Renode 自带 stm32f4_discovery-kit 平台描述，装机即可用。
#   两条通道语义一致：出现 `[boot]` / `Ocean_eOS demo` 即 PASS；缺工具退出码 2（不是失败）。
#
# 已知限制（V0.6 实测）：Renode 的 STM32F4 I2C 模型在无挂载从设备时不置 ADDR/AF，
# 固件的 i2c probe（sht30 @0x44）只能跑满 spin 等不到应答 → 卡在 `[init] 2 hdf` 之后。
# 固件里那条 "PE 回读自检" 是专为 QEMU 写的绕行（QEMU 的 I2C1 是 unimplemented、读回 0，
# 固件直接跳过），Renode 寄存器是真的所以绕不过去。这是模拟器模型差异，不是固件缺陷 ——
# QEMU 通道完整覆盖 [boot] 断言，verify_all.sh 会把 Renode 的这类失败记成 SKIP。
#
# 安装（避开被墙的 GitHub release，用官方独立下载站）：
#   mkdir -p ~/renode && cd ~/renode
#   wget https://builds.renode.io/renode-latest.linux-portable.tar.gz
#   tar xf renode-latest.linux-portable.tar.gz --strip-components=1
#   export PATH="$HOME/renode:$PATH"
#
# 用法：
#   bash tools/sim/run_renode.sh
#   bash tools/sim/run_renode.sh build/freertos-min/eos_app.elf
#   EOS_SIM_SECS=20 bash tools/sim/run_renode.sh        # 超时（Renode 启动比 QEMU 慢）
#
# 退出码：0 通过 / 1 没输出或超时 / 2 环境缺东西

set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
cd "$ROOT" || exit 2

ELF=${1:-$ROOT/build/freertos/eos_app.elf}
SECS=${EOS_SIM_SECS:-180}
LOG=${EOS_SIM_LOG:-/tmp/eos_renode.log}
UART=/tmp/eos_renode_uart.log          # 与 eos.resc 里的 $uartlog 保持一致
RESC=${EOS_RENODE_RESC:-$ROOT/tools/sim/eos.resc}
# Renode 自身日志级别：默认 1。
#
# 为什么不是 0：0 会把所有 [INFO] 压掉，包括 `System bus created` 与
# `Starting emulation` —— 这两行是判断"Renode 到底启没启起来"的唯一线索。
# 压到 0 以后一旦失败就是全黑箱，只能靠外层 timeout 等到超时，什么也拿不到。
# 1 只保留 INFO/ERROR，5 秒运行期也就十几行，代价可以接受；
# 要看 DEBUG 时用 EOS_RENODE_LOGLEVEL=3 单独调试。
#
# 另外别再拿嵌套 timeout 控时长：resc 自己 sleep 5 + quit，进程会正常退出。
# 外层再套 timeout 只会制造"到底谁杀谁"的混乱（实测出现过内层 120 不生效、
# 外层 180 才收走的情况）。
LVL=${EOS_RENODE_LOGLEVEL:-1}

command -v renode >/dev/null 2>&1 || {
    echo "[renode] 缺 renode（GitHub release 直连常被墙，用官方独立下载站的 portable 包）："
    echo "         mkdir -p ~/renode && cd ~/renode"
    echo "         wget https://builds.renode.io/renode-latest.linux-portable.tar.gz"
    echo "         tar xf renode-latest.linux-portable.tar.gz --strip-components=1"
    echo "         export PATH=\"\$HOME/renode:\$PATH\""
    exit 2
}
if [ ! -f "$ELF" ]; then
    echo "[renode] 缺 ELF：$ELF"
    echo "         先构建：cmake --preset freertos && cmake --build build/freertos -j"
    exit 2
fi
if [ ! -f "$RESC" ]; then
    echo "[renode] 缺平台脚本：$RESC"
    exit 2
fi

# 默认走 eos.resc 里的相对路径（ROOT 下 build/freertos/eos_app.elf）；指定 $1 时另生成临时 resc。
echo "[renode] elf=$ELF  时长=resc 自控（sleep 5 + quit）"
echo "[renode] log=$LOG  uart=$UART  logLevel=$LVL"
echo "[renode] 平台 repl 用 stm32f4_discovery-kit 的 SoC 模型；板上有哪些器件由固件侧板级 yaml 决定"

# headless（--disable-gui）下 showAnalyzer 只服务 GUI，控制台拿不到任何 UART 字节。
# 这就是最初「Renode 看起来卡住」的真相：固件一直在跑，只是输出没接到任何地方。
# UART 由 eos.resc 里的 CreateFileBackend 落盘到 $uartlog；每次跑前清空，避免读到残留。
rm -f "$UART"

# 用**位置参数**传脚本（README 标准用法：renode [flags] [file]），不用 -e：
# 实测 -e 在非 TTY（管道/重定向）下不执行；且 -e 官方语义是"在脚本之后执行"，
# 也当不了给脚本预设变量。位置参数则由 Renode 直接当启动脚本跑，行为确定。
#
# 总是生成临时 resc 并把 $elf 换成绝对路径：Renode 的 @ 相对路径基准（cwd 还是
# 脚本目录）不值得赌，绝对路径消除歧义，顺带天然支持 $1 指定别的 ELF。
TMP_RESC=$(mktemp /tmp/eos_renode_XXXXXX)
sed -e "s#^\\\$elf=.*#\$elf=@$ELF#" \
    -e "s#^logLevel .*#logLevel $LVL#" \
    "$RESC" >"$TMP_RESC"

# Renode 的 --console 依赖真实终端：stdout 被管道/重定向（非 TTY）时，它加载完
# monitor.py 就停住，脚本不执行（实测：日志只剩一行 INFO，无 System bus created）。
# 用 script 分配伪 TTY 还原交互终端行为；script 是 util-linux 自带，无需额外安装。
# -e 让 script 返回被执行命令的退出码（util-linux >= 2.28）。
# 不再在 renode 外面套 timeout：resc 自己 sleep 5 + quit，进程会正常退出。
# 嵌套 timeout 只会制造"谁杀谁"的混乱——实测出现过内层 120 不生效、外层 180 才收走，
# 白白多等 60 秒且退出码变成 124。真要兜底由调用方（verify_all 的 timeout）负责。
RUN_CMD="renode --disable-gui --console $TMP_RESC"

if command -v python3 >/dev/null 2>&1 && [ -f tools/sim/pty_run.py ]; then
    # 首选 pty_run.py：子进程拿到真 pty，父进程直接 read + 立即落盘，超时 SIGKILL。
    # 比 script 可靠 —— script 在子进程退出后会等 pty master 读到 EIO，某些环境里
    # 永远不返回，把整个脚本挂死在调用处（UART 文件都没生成，看起来像 Renode 没启动）。
    rm -f "$LOG"
    # 超时用 $SECS（默认 180，调用方可用 EOS_SIM_SECS 收紧）。
    # 曾硬编码 45：手动跑只要 14 秒，但全量验收时前面刚跑完 4 组 ctest + 覆盖率，
    # Renode 的 .NET 启动被拖到 45 秒都没到 SVD 加载，UART 文件还没生成就被杀，
    # 判成"启动内容有问题"——实际是等了不够久。
    python3 tools/sim/pty_run.py "$SECS" "$LOG" \
        renode --disable-gui --console "$TMP_RESC" >/dev/null 2>&1
    rc=$?
    [ -s "$LOG" ] && cat "$LOG"
elif command -v script >/dev/null 2>&1; then
    # 退路：util-linux 的 script。现场靠 typescript 文件收，-f 每块 flush；
    # 外面套 timeout -s KILL，防止 script 自己挂住时不返回。
    rm -f "$LOG"
    timeout -s KILL "$SECS" script -q -f -e -c "$RUN_CMD" "$LOG" >/dev/null 2>&1
    rc=$?
    [ -s "$LOG" ] && cat "$LOG"
else
    # 没有 script 时退回直连（可能仍受非 TTY 限制，至少给出可诊断的日志）
    timeout -k 5 "$SECS" renode --disable-gui --console "$TMP_RESC" 2>&1 | tee "$LOG"
    rc=${PIPESTATUS[0]}
fi

rm -f "$TMP_RESC"

# 与 run_qemu.sh 同一套判据：服务全起 / 设备数对得上 / 栈不超预算 / 无异常字样。
# 只查"有没有 [boot]"等于只证明执行到了打印语句，不能证明跑对了。
#
# 期望设备数必须从**这块 ELF 自己那块板**的 yaml 取，不能读源码树的 board/gen：
# board/gen 是所有板共用的输出目录，谁最后构建谁覆盖。S3 用 devebox（7 设备）构建完，
# board/gen 就变成 7；此时跑 Renode 专用板（5 设备）必然报 "5 == 7" ——
# 那是测试基础设施在对错东西，不是固件少起了两个设备。
EXPECT_DEV=""
BOARD_NAME=""
BUILD_DIR=$(cd "$(dirname "$ELF")" && pwd)
CACHE="$BUILD_DIR/CMakeCache.txt"
if [ -f "$CACHE" ]; then
    BOARD_NAME=$(sed -n 's/^BOARD:[A-Z]*=//p' "$CACHE" 2>/dev/null | head -1)
fi
if [ -n "$BOARD_NAME" ] && [ -f "board/targets/$BOARD_NAME.yaml" ]; then
    EXPECT_DEV=$(grep -cE '^[[:space:]]*-[[:space:]]*path:' "board/targets/$BOARD_NAME.yaml" || true)
    echo "[renode] 板=$BOARD_NAME，yaml 声明 $EXPECT_DEV 个设备"
elif [ -f board/gen/board_devices.c ]; then
    # 取不到板名时退回老办法，但要说明这是退路（可能数的是别的板）
    EXPECT_DEV=$(grep -c '{ \.path = ' board/gen/board_devices.c || true)
    echo "[renode] 注意：取不到板名（${CACHE} 无 BOARD 项），按 board/gen 数 ${EXPECT_DEV} 个设备"
fi
CHECK_ARGS=()
[ -n "$EXPECT_DEV" ] && [ "$EXPECT_DEV" -gt 0 ] && CHECK_ARGS+=(--devices "$EXPECT_DEV")

# 断言源优先 FileBackend 的纯串口流；若该文件没生成（CreateFileBackend 在某些
# Renode 版本/平台下静默失败），退回 Renode 日志 —— console 模式下 UART 会被打成
# `[INFO] usart1: ...`，文本内容与串口流一致，同样可断言。
CHECK_SRC=$UART
if [ ! -s "$UART" ] && [ -s "$LOG" ]; then
    CHECK_SRC=$LOG
    echo "[renode] 注意：$UART 为空，改用 Renode 日志断言（[INFO] usart1 行）"
fi

if [ -f tools/sim/check_boot.py ] && command -v python3 >/dev/null 2>&1; then
    if python3 tools/sim/check_boot.py "$CHECK_SRC" "${CHECK_ARGS[@]}"; then
        echo "[renode] PASS：固件被执行，且启动内容自洽"
        grep -m3 -E "Ocean_eOS demo|\[boot\]" "$CHECK_SRC" | sed 's/^/         /'
        exit 0
    fi
    echo "[renode] FAIL：跑起来了但启动内容有问题（见上面 ✗ 项）"
    exit 1
fi

if grep -qE "Ocean_eOS demo|\[boot\]" "$CHECK_SRC"; then
    echo ""
    echo "[renode] PASS（降级判据：只查标记，未做内容断言）"
    grep -m3 -E "Ocean_eOS demo|\[boot\]" "$CHECK_SRC" | sed 's/^/         /'
    exit 0
fi

echo ""
echo "[renode] FAIL：没拿到启动日志（rc=$rc）"
echo "         串口（$UART）末 15 行："
tail -15 "$UART" 2>/dev/null | sed 's/^/         /'
echo "         Renode 日志（$LOG）末 8 行："
tail -8 "$LOG" 2>/dev/null | sed 's/^/         /'
echo "         排错顺序：① EOS_RENODE_LOGLEVEL=3 看它停在哪一步"
echo "                   ② 确认 ELF 是 freertos 目标产物（不是 native 的）"
echo "                   ③ 平台描述里的 RAM/FLASH 是否覆盖固件用量（size 看 data+bss）"
exit 1
