#!/usr/bin/env bash
# run_two_node.sh —— V7-6：两个节点经 UART 完成 KV 同步 + 跨节点触发，并测往返
#
# 为什么不用 QEMU + Renode（立项书 §11 的原方案）：
#   QEMU 的 netduinoplus2/olimex-stm32-h405 两个 F4 机型都只暴露 serial_hd(0)，
#   也就是**只有一路 USART1**，而它已经被控制台占满。链路要连续搬二进制帧，
#   控制台要持续出文本日志，复用一条线会让日志被帧字节污染成乱码，判读立刻失效。
#   所以两节点都用 Renode：它的 stm32f4_discovery-kit 平台暴露 usart1..usart6，
#   可以 usart1 出日志、usart2 走链路。这条偏离记在变更单 1.8。
#
# 为什么两个节点放在**同一个 Renode 实例**里、用 CreateUARTHub 直连：
#   起两个进程再用 socket 桥，各跑一套仿真时间轴，时序不确定，而且
#   CreateServerSocketTerminal 的参数/版本差异大、报错含糊。CreateUARTHub 是
#   官方 machine-to-machine 文档的标准做法：单进程、同一时间轴、事件顺序可复现，
#   "一边 TX 另一边必收到"由模型层保证。见 two_node.resc.tmpl。
#
# 判据（对应立项书 §8 V7-6）：
#   ① 两节点各自打出 `[dist] node=N 链路就绪`
#   ② B 收到 A 写的 probe.kv（KV 同步通了）
#   ③ A 收到 B 回的 ACK（跨节点触发通了），且 rtt_us < 50000
#
# 用法：
#   bash tools/sim/run_two_node.sh              # 完整跑一次（构建 + 仿真 + 判读）
#   bash tools/sim/run_two_node.sh --no-build   # 复用上次构建（改脚本时快一点）
#   bash tools/sim/run_two_node.sh --secs 40    # 放宽仿真时长
#
# 退出码：0 三条判据全过；1 有判据没过；2 缺工具。

set -uo pipefail

ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT" || exit 2

SECS=20
NO_BUILD=0
RTT_MAX_US=50000                     # 立项书 V7-6 的"往返 < 50 ms"

while [ $# -gt 0 ]; do
    case "$1" in
        --secs)     shift; SECS=${1:-20} ;;
        --no-build) NO_BUILD=1 ;;
        -h|--help)  sed -n '2,28p' "$0"; exit 0 ;;
        *) echo "未知参数：$1" >&2; exit 2 ;;
    esac
    shift
done

for t in renode arm-none-eabi-gcc cmake; do
    command -v "$t" >/dev/null 2>&1 || {
        echo "缺 $t" >&2
        echo "  Renode: https://renode.io  （或用便携版 renode-*.tar.gz）" >&2
        echo "  ARM  : sudo apt install gcc-arm-none-eabi ninja-build" >&2
        exit 2
    }
done

BASE=build/two-node
BOARD=stm32f4ve-devebox-renode
mkdir -p "$BASE"

# ─────────────────────────── ① 构建两份固件 ───────────────────────────
build_node() {
    local id=$1 dir="$BASE/node$1" log="$BASE/node$1/build.log"
    mkdir -p "$dir"
    echo "  [node$id] 配置 + 构建"
    if ! cmake -S . -B "$dir" -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/arm-none-eabi.cmake \
            -DCMAKE_BUILD_TYPE=Debug \
            -DOS_TARGET=freertos -DBOARD="$BOARD" \
            -DEOS_DIST_LINK=ON -DEOS_DIST_NODE_ID="$id" \
            -DEOS_APP_DEMO=ON > "$log" 2>&1; then
        echo "   ❌ 配置失败（$log）"
        tail -20 "$log" | sed 's/^/      /'
        return 1
    fi
    if ! cmake --build "$dir" -j "$(nproc 2>/dev/null || echo 4)" >> "$log" 2>&1; then
        echo "   ❌ 构建失败（$log）"
        grep -nE "error|Error|undefined reference|FAILED" "$log" | head -12 | sed 's/^/      /'
        echo "      ……（尾部）"
        tail -6 "$log" | sed 's/^/      /'
        return 1
    fi
    [ -f "$dir/eos_app.elf" ] || { echo "   ❌ 没有产出 eos_app.elf"; return 1; }
    return 0
}

if [ "$NO_BUILD" -eq 0 ]; then
    echo "== 构建两节点固件 =="
    build_node 1 || exit 1
    build_node 2 || exit 1
else
    echo "== 复用已有构建（--no-build）=="
    for i in 1 2; do
        [ -f "$BASE/node$i/eos_app.elf" ] || { echo "缺 $BASE/node$i/eos_app.elf，先不带 --no-build 跑一次" >&2; exit 2; }
    done
fi

# ─────────────────────────── ② 生成 resc ───────────────────────────
# 替换串必须以 `@` 开头：Renode 的变量赋值是 `$var=@值`，那个 `@` 是"字面量/路径"
# 的标记，不是占位符的一部分。模板里写 `$elf1=@ELF1@`，若把 `@ELF1@` 直接换成路径，
# 结果变成 `$elf1=/home/...`，Renode 1.17 会报
#   Could not tokenize here: $elf1=/home/...  ^
# 然后**跳过这一行继续往下跑**（只给 WARNING），于是 $elf1 为空、LoadELF 失败，
# 最终表现仍然是"日志为空"，看不出是赋值语法的问题。
# 所以模板保留 `@`，只把中间的占位符换掉。
sed -e "s|@ELF1@|@$ROOT/$BASE/node1/eos_app.elf|" \
    -e "s|@ELF2@|@$ROOT/$BASE/node2/eos_app.elf|" \
    -e "s|@UARTLOG1@|@$ROOT/$BASE/node1/uart.log|" \
    -e "s|@UARTLOG2@|@$ROOT/$BASE/node2/uart.log|" \
    -e "s|@SECS@|$SECS|" \
    tools/sim/two_node.resc.tmpl > "$BASE/two_node.resc"
rm -f "$BASE/node1/uart.log" "$BASE/node2/uart.log"

# ─────────────────────────── ③ 单实例跑两个机器 ───────────────────────────
echo "== 启动两节点（${SECS}s，单 Renode 实例双机器）=="

# 两个坑，都已经踩过：
#   ① 参数是 `--console`，不是 `-q`。传 -q 时 Renode 认为参数有误，打完 help 就退出，
#      日志里只剩 `--robot-debug-on-error BOOLEAN` 这种帮助文本，uart.log 压根不生成。
#   ② `--console` 在 stdout 不是 TTY 时会"加载完 monitor.py 就停住，脚本不执行"。
#      所以必须经 pty_run.py（pty.fork 给子进程一个真 pty），不能直接重定向。
#      这两条与 run_renode.sh 完全一致 —— 那边是验证过的调用方式，照抄比自己试快。
if command -v python3 >/dev/null 2>&1 && [ -f tools/sim/pty_run.py ]; then
    python3 tools/sim/pty_run.py "$((SECS + 30))" "$BASE/renode.log" \
        renode --disable-gui --console "$BASE/two_node.resc" >/dev/null 2>&1
    RENODE_RC=$?
else
    echo "   ⚠ 缺 python3 或 tools/sim/pty_run.py，退回直连（非 TTY 下脚本可能不执行）"
    timeout $((SECS + 30)) renode --disable-gui --console "$BASE/two_node.resc" \
        > "$BASE/renode.log" 2>&1
    RENODE_RC=$?
fi
if [ "$RENODE_RC" -eq 124 ]; then
    echo "   ⚠ Renode 超时被强杀（resc 里的 sleep ${SECS}s + quit 没走完）"
fi

# ─────────────────────────── ④ 判读 ───────────────────────────
LOG1="$BASE/node1/uart.log"
LOG2="$BASE/node2/uart.log"
FAILED=0

echo
echo "== 判读 =="

# 没有输出时，病因在 Renode 而不是固件 —— 把它的尾部摊出来。
# 注意不要用 "grep -i error" 当判据：--console 会把 monitor 回显一起写进日志，
# 里面本来就有 "robot-debug-on-error" 这种含 error 字样的正常文本，
# 那样只会得到一条假告警（上一版正是如此）。
if [ ! -s "$LOG1" ] && [ ! -s "$LOG2" ]; then
    echo "   ⚠ 两节点都没有输出，Renode 日志尾部："
    tail -20 "$BASE/renode.log" 2>/dev/null | sed 's/^/      /'

    # 分离诊断：把 node2 段与链路段砍掉，只起 node1。
    # 这一步能把两个完全不同的病因分开 ——
    #   · 单机器有字节 → 固件/平台没问题，坏在 node2 段或 usart2 链路
    #   · 单机器也没字节 → 与链路无关，坏在固件或平台描述
    # 不做这一步的话，两种病因的表现一模一样（都是"日志为空"），只能靠猜。
    echo
    echo "   → 分离诊断：只起 node1（去掉 node2 与链路段）"
    awk '/^# ── 节点 2 ──/{exit} {print}' "$BASE/two_node.resc" > "$BASE/one_node.resc"
    printf '\nlogLevel 1\nstart\nsleep 5\nquit\n' >> "$BASE/one_node.resc"
    rm -f "$LOG1"
    if command -v python3 >/dev/null 2>&1 && [ -f tools/sim/pty_run.py ]; then
        python3 tools/sim/pty_run.py 40 "$BASE/one_node.log" \
            renode --disable-gui --console "$BASE/one_node.resc" >/dev/null 2>&1
    fi
    if [ -s "$LOG1" ]; then
        echo "      ✔ 单机器有字节 → 固件与平台描述没问题，坏在 node2 段或 usart2 链路"
        head -6 "$LOG1" | sed 's/^/        /'
    else
        echo "      ✘ 单机器也没有字节 → 与链路无关，坏在固件或平台描述"
        tail -12 "$BASE/one_node.log" 2>/dev/null | sed 's/^/        /'
    fi
fi

for pair in "1:$LOG1" "2:$LOG2"; do
    id=${pair%%:*}; log=${pair#*:}
    if [ ! -s "$log" ]; then
        echo "   ✘ node$id 日志为空（固件没跑出任何字节）"
        # 自动把 renode.log 里与这台机器 / ELF 装载相关的行捞出来。
        # 以前这里只说"先看上面 renode.log 的报错"，而 renode.log 动辄上千行、
        # 真正的 WARNING（比如 Could not tokenize / LoadELF 失败）夹在中间，
        # 每次都要人再去翻一遍。诊断信息应该在失败的那一行旁边。
        echo "      renode.log 里与 node$id / ELF 相关的行："
        grep -inE "node$id|loadelf|\.elf|could not|error|warn|exception" \
            "$BASE/renode.log" 2>/dev/null | head -12 | sed 's/^/        /' \
            || echo "        （renode.log 里没有匹配行 —— 看 $BASE/renode.log 开头）"
        echo "      产出物：$(ls -la "$BASE/node$id/" 2>/dev/null | tail -n +2 | awk '{print $5" "$9}' | tr '\n' ' ')"
        FAILED=1
        continue
    fi
    if grep -qE "\[dist\] node=$id .*链路就绪" "$log"; then
        echo "   ✔ node$id 链路就绪"
    else
        echo "   ✘ node$id 没有打出链路就绪（USART2 初始化或 dist_node_boot 失败）"
        # 打**全部** [dist] 行，不只尾部几行 —— 故障点可能在"链路就绪"之后，
        # 只 tail 会把关键线索截掉（上一版就这么漏掉了 kv/rtt 是否存在）。
        grep -E "\[dist\]" "$log" | head -20 | sed 's/^/      /'
        FAILED=1
    fi
done

# ② KV 同步：B 必须收到 A 写的 probe.kv
if [ -s "$LOG2" ] && grep -q "\[dist\] kv recv probe.kv=" "$LOG2"; then
    echo "   ✔ 跨节点 KV 同步（node2 收到 $(grep -o 'probe.kv=[0-9]*' "$LOG2" | tail -1)）"
else
    # 这里要给"发端有没有发"和"收端收到了什么"两边的证据，
    # 否则"没收到"到底是没发、发不出去、还是收不了，全靠猜。
    echo "   ✘ node2 没收到 probe.kv（KV 同步没通）"
    echo "      node1 发了 $(grep -c '\[dist\] kv set' "$LOG1" 2>/dev/null || echo 0) 次 kv set"
    grep -E "\[dist\]" "$LOG2" 2>/dev/null | head -10 | sed 's/^/      node2| /'
    FAILED=1
fi

# ③ 往返：A 必须收到 ACK 且 < 50 ms
RTT=$(grep -oE "\[dist\] rtt_us=[0-9]+" "$LOG1" 2>/dev/null | tail -1 | cut -d= -f2)
if [ -z "${RTT:-}" ]; then
    echo "   ✘ node1 没有 rtt_us 输出（跨节点触发没通）"
    echo "      node1 侧：$(grep -c 'trigger 发送失败' "$LOG1" 2>/dev/null || echo 0) 次发送失败，" \
         "$(grep -c 'peer 无响应' "$LOG1" 2>/dev/null || echo 0) 次对端无响应"
    echo "      node1 收到了 $(grep -c 'recv req' "$LOG1" 2>/dev/null || echo 0) 个请求，" \
         "node2 收到了 $(grep -c 'recv req' "$LOG2" 2>/dev/null || echo 0) 个请求"
    FAILED=1
elif [ "$RTT" -le "$RTT_MAX_US" ]; then
    echo "   ✔ 往返 ${RTT} us ≤ ${RTT_MAX_US} us"
else
    echo "   ✘ 往返 ${RTT} us 超过 ${RTT_MAX_US} us"
    FAILED=1
fi

echo
if [ "$FAILED" -ne 0 ]; then
    echo "V7-6 未通过。日志："
    echo "  $LOG1"
    echo "  $LOG2"
    echo "  $BASE/renode.log"
    echo
    echo "常见分岔："
    echo "  · renode.log 有 error/not found → 平台描述或外设标签（usart2）问题"
    echo "  · 出了 [boot] 但没有 [dist] → 固件没开 EOS_DIST_LINK，或 dist_node_boot 提前返回"
    echo "  · 都就绪但没 rtt/kv      → USART2 波特率不一致（APB1 分频），或 hub 没 Start"
    echo "  · rtt 有但 kv 没有       → 先看 bridge 方向是否单向（多半是 uart_link_read 没读到）"
    exit 1
fi

echo "V7-6 通过：两节点 UART 链路完成 KV 同步 + 跨节点触发（RTT ${RTT} us）"
exit 0
