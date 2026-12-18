#!/usr/bin/env bash
#
# run_qemu.sh —— QEMU 冒烟：只回答一个问题「这个 ELF 到底能不能被执行」
#
# 它验证：向量表、复位入口、时钟配置、newlib 桩、FreeRTOS 起调度、USART1 出字
# 它不验证：任何外设行为（QEMU 的 STM32F4 没有 GPIO/I2C 模型）
#
# 用法：
#   bash tools/sim/run_qemu.sh
#   bash tools/sim/run_qemu.sh build/freertos-min/eos_app.elf
#   EOS_SIM_SECS=15 bash tools/sim/run_qemu.sh
#   EOS_QEMU_EXTRA="-serial null -serial stdio" bash tools/sim/run_qemu.sh
#
# 判据：出现 `Ocean_eOS demo` 或 `[boot]` 即 PASS。
# 退出码：0 通过 / 1 没输出或超时 / 2 环境缺东西

set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
ELF=${1:-$ROOT/build/freertos/eos_app.elf}
SECS=${EOS_SIM_SECS:-10}
LOG=${EOS_SIM_LOG:-/tmp/eos_qemu.log}
EXTRA=${EOS_QEMU_EXTRA:-}

command -v qemu-system-arm >/dev/null 2>&1 || {
    echo "[qemu] 缺 qemu-system-arm：sudo apt install qemu-system-arm"
    exit 2
}
if [ ! -f "$ELF" ]; then
    echo "[qemu] 缺 ELF：$ELF"
    echo "       先构建：cmake --preset freertos && cmake --build build/freertos -j"
    exit 2
fi

echo "[qemu] elf=$ELF  timeout=${SECS}s  log=$LOG"
# ELF 预检（不需要 QEMU）：向量表 [0]=初始 SP，[1]=Reset_Handler。
# 用 readelf 读（地址带 0x 前缀，比 objdump -s 的空格对齐好解析），objdump 作回退。
# 意义：这两条不满足就不是"仿真器不支持"，而是固件/链接脚本错了 —— 早一步分清，省一轮来回。
swap4() { printf '%s' "$1" | sed 's/\(..\)\(..\)\(..\)\(..\)/\4\3\2\1/'; }
vt=""
if command -v arm-none-eabi-readelf >/dev/null 2>&1; then
    vt=$(arm-none-eabi-readelf -x .isr_vector "$ELF" 2>/dev/null \
         | grep -m1 -E '0x[0-9a-fA-F]{8}[[:space:]]' || true)
fi
if [ -z "$vt" ] && command -v arm-none-eabi-objdump >/dev/null 2>&1; then
    vt=$(arm-none-eabi-objdump -s -j .isr_vector "$ELF" 2>/dev/null \
         | grep -m1 -E '[0-9a-fA-F]{8}[[:space:]]+[0-9a-fA-F]{8}' || true)
fi
if [ -n "$vt" ]; then
    read -r -a w <<< "$vt"
    # readelf 首个 token 是 0x 地址；objdump 没有。按 token 数对齐。
    if [ "${w[0]#0x}" != "${w[0]}" ]; then sp=$(swap4 "${w[1]:-}"); rh=$(swap4 "${w[2]:-}")
    else                            sp=$(swap4 "${w[0]:-}"); rh=$(swap4 "${w[1]:-}"); fi
    echo "[qemu] 向量表：SP=0x$sp  Reset=0x$rh"
    case "$sp" in
        20*) : ;;
        *) echo "[qemu] ⚠ 初始 SP 不在 SRAM（0x20xxxxxx）—— 链接脚本或启动文件有问题"; exit 1 ;;
    esac
    case "$rh" in
        080*) : ;;
        *) echo "[qemu] ⚠ Reset_Handler 不在 FLASH（0x080xxxxx）—— 链接脚本或向量表有问题"; exit 1 ;;
    esac
else
    # 静默跳过是最坏的处理：上一版就是这样，看着像"预检通过"，其实是没解析到
    echo "[qemu] ⚠ 未能解析 .isr_vector（缺 readelf/objdump 或段名不同）—— 未做向量表预检"
fi

# ── 机型选择 ──
# 两台都能跑 Cortex-M4F 的 F4 机型，但**不是等价的两台**：
#   netduinoplus2      = STM32F405RG，QEMU 有完整 stm32f405_soc 模型，
#                        serial_hd(0) 接 USART1(@0x40011000) —— 与我们的控制台一致
#   olimex-stm32-h405  = 同为 F405，但串口接线不同，同一份固件未必出字
# 上一版这里 vacuous：`$MACHINE` / `$DESC` 从未定义，`set -u` 直接崩在这行，
# QEMU 一次也没真正启动 —— 却被上层读成"QEMU 无 F4 机型"，S4 因此退化成 SKIP。
# 现在默认按顺序试两台：第一台出字就用它，两台都 0 字节才判固件问题。
MACHINES=${EOS_QEMU_MACHINE:-netduinoplus2 olimex-stm32-h405}

for MACHINE in $MACHINES; do
    case "$MACHINE" in
        netduinoplus2)     DESC="STM32F405RG（stm32f405_soc，USART1 @0x40011000）" ;;
        olimex-stm32-h405) DESC="STM32F405（olimex 板，串口接线不同）" ;;
        *)                 DESC="用户指定机型" ;;
    esac
    echo "[qemu] machine=$MACHINE（$DESC）"

    # shellcheck disable=SC2086
    # 不用 -nographic：它等价于 -serial mon:stdio，把 QEMU 自身的报错也塞进 monitor，
    # 结果"固件没输出"时连 QEMU 的错都看不见（VM 上就是这么得到一份空日志的）。
    # 拆开写：串口独占 stdio，QEMU 的错走 stderr —— 两者都能被 tee 抓到。
    timeout "$SECS" qemu-system-arm \
        -M "$MACHINE" \
        -display none -monitor none -serial stdio \
        -kernel "$ELF" \
        $EXTRA 2>&1 < /dev/null | tee "$LOG"
    rc=${PIPESTATUS[0]}

    if [ -s "$LOG" ]; then
        break
    fi
    echo "[qemu] ↑ $MACHINE 在 ${SECS}s 内 0 字节输出，换下一台"
done

# 判据不只看"有没有 [boot]"：服务是否全起、设备数是否与板级表一致、栈是否超预算、
# 有没有 HardFault —— 全在同一行日志里，读它才叫验证过。
#
# 期望设备数必须从**这块 ELF 自己的板**取，不能读源码树的 board/gen：
# board/gen 是所有板共用的输出目录，谁最后构建谁覆盖。实测踩过两次——
# Renode 专用板（5 设备）构建完覆盖了 board/gen，回来跑 QEMU 的 devebox（7 设备）
# 就报「7 == 5」，固件明明是好的。要看的是"这块固件自己那块板有几个设备"。
EXPECT_DEV=""
BOARD_NAME=""
BUILD_DIR=$(cd "$(dirname "$ELF")" 2>/dev/null && pwd)
CACHE="$BUILD_DIR/CMakeCache.txt"
if [ -f "$CACHE" ]; then
    BOARD_NAME=$(sed -n 's/^BOARD:[A-Z]*=//p' "$CACHE" 2>/dev/null | head -1)
fi
if [ -n "$BOARD_NAME" ] && [ -f "board/targets/$BOARD_NAME.yaml" ]; then
    EXPECT_DEV=$(grep -cE '^[[:space:]]*-[[:space:]]*path:' "board/targets/$BOARD_NAME.yaml" || true)
    echo "[qemu] 板=$BOARD_NAME，yaml 声明 $EXPECT_DEV 个设备"
elif [ -f board/gen/board_devices.c ]; then
    EXPECT_DEV=$(grep -c '{ \.path = ' board/gen/board_devices.c || true)
    echo "[qemu] 注意：取不到板名（${CACHE} 无 BOARD 项），按 board/gen 数 ${EXPECT_DEV} 个设备"
fi
CHECK_ARGS=()
[ -n "$EXPECT_DEV" ] && [ "$EXPECT_DEV" -gt 0 ] && CHECK_ARGS+=(--devices "$EXPECT_DEV")

# ── 无输出时的诊断 ──
# 上一版这段只写在"没有 python3"的降级路径里：只要有 python3，check_boot 就把
# 控制流 exit 1 带走了，诊断**永远不执行**。VM 上正是有 python3 —— 于是"零输出"
# 只得到一句"启动内容有问题"，拿不到任何能定位的证据，等于白跑一轮。
# 现在抽成函数，任何 "没有 [boot]" 的出口都过一遍。
diagnose_no_boot() {
    echo ""
    echo "[qemu] 诊断：${SECS}s 内没有 [boot]，另抓 2 秒中断/异常记录"

    # ① 串口到底出了什么字。哪怕只有 [clock] WARN，也说明固件进到 SystemInit 了 ——
    #    这一条比任何断言都先决定"往哪查"。
    if [ -s "$LOG" ]; then
        local n
        n=$(wc -l < "$LOG" 2>/dev/null || echo 0)
        echo "       ── 串口输出全文（${n} 行）──"
        head -30 "$LOG" | sed 's/^/         /'
        [ "${n:-0}" -gt 30 ] && echo "         …（其余 $((n-30)) 行见 $LOG）"
    else
        echo "       ── 串口输出：0 字节（固件没执行到第一次 printf，或控制台被关掉）──"
    fi

    rm -f /tmp/eos_qemu_int.log
    timeout 2 qemu-system-arm -M "$MACHINE" -display none -monitor none -serial stdio \
        -kernel "$ELF" -d int,guest_errors -D /tmp/eos_qemu_int.log \
        >/dev/null 2>&1 < /dev/null || true
    if [ ! -s /tmp/eos_qemu_int.log ]; then
        echo "       异常日志也是空的 → QEMU 没执行到 CPU（检查 ELF 是否 ARM 目标 / 入口地址）"
        return
    fi
    # 只统计"异常类型"，不打印原始流水：SysTick 每 1 ms 一次，2 秒两千行，
    # 直接 tail 只会得到一屏 SysTick，真正有用的 HardFault 反而被冲走。
    echo "       ── 异常统计（2 秒内）──"
    grep -oE 'exception [0-9]+ \[[^]]*\]' /tmp/eos_qemu_int.log 2>/dev/null \
        | sort | uniq -c | sort -rn | head -6 | sed 's/^/         /'
    # 编号是 QEMU 的 EXCP_*，不是 ARM 向量号。这两个编号体系完全不同：
    #   1=EXCP_UDEF 未定义指令    2=EXCP_SWI（FreeRTOS 起首个任务会用到，正常）
    #   3=EXCP_PREFETCH_ABORT     4=EXCP_DATA_ABORT
    #   5=EXCP_IRQ（SysTick 等都走这条，正常）  6=EXCP_FIQ
    #   17/18=EXCP_INVSTATE（跳到非 Thumb 地址 / 函数指针 NULL）
    # 上一版按 ARM 向量号写 (3|4|5|6)，把正常 IRQ 当致命、把真正的
    # Undefined Instruction 漏掉 —— 判读打印"未见任何异常"，而日志第一行就是它。
    local fatal
    fatal=$(grep -cE 'exception (1|3|4|6|17|18) \[' /tmp/eos_qemu_int.log 2>/dev/null || true)
    echo "       ── 判读 ──"
    if [ "${fatal:-0}" -gt 0 ]; then
        if grep -qE 'exception (17|18) \[' /tmp/eos_qemu_int.log 2>/dev/null; then
            echo "         有 INVSTATE UsageFault（异常 17/18）—— PC 跳到了非 Thumb 地址"
            echo "         最常见：函数指针是 NULL 或未初始化（blx 0），或跳进了数据区"
            echo "         典型现场是 newlib 的 __sflush_r 调 FILE->_write，而没跑过 __sinit"
        elif grep -q 'exception 1 \[' /tmp/eos_qemu_int.log 2>/dev/null; then
            echo "         有 Undefined Instruction（异常 1）—— 执行到了非法指令"
            echo "         最常见原因：-mfloat-abi=hard 但启动时没使能 FPU（SCB->CPACR 的 CP10/CP11），"
            echo "         第一条 VADD/VPUSH 就炸；其次是跳到了数据区或指令集状态错（Thumb 位）"
        else
            echo "         有访存异常（3=取指 / 4=数据 / 6=FIQ）—— 启动链路或向量表问题"
        fi
        echo "         末 10 行："
        tail -10 /tmp/eos_qemu_int.log | sed 's/^/           /'
    elif grep -q 'exception 5 \[' /tmp/eos_qemu_int.log 2>/dev/null; then
        echo "         只有 IRQ（异常 5）在跑 → 固件活着、调度在转，但 USART1 没出字"
        echo "         查：USART1 时钟使能、GPIOA 复用配置、console 是否绑到 USART1"
    elif grep -q 'exception 2 \[' /tmp/eos_qemu_int.log 2>/dev/null; then
        echo "         只有 SVC（异常 2）—— 走到调度器启动就停了，首个任务没跑起来"
    else
        echo "         未见任何异常 → 固件可能卡在某个轮询等待（等 RCC/HSE/PLL 标志位）"
        echo "         QEMU 的 stm32f405_soc 没有 RCC 模型，任何「等标志位置位」的死循环都会永远等下去"
    fi

    # ③ 最后执行到哪。`-d int` 只给异常类型不给 PC，定位还得靠 in_asm 的最后几块。
    #    把这一步也自动化：否则每次都要人再跑一轮 -d in_asm，一轮就是十分钟。
    echo "       ── 最后执行的指令块 ──"
    rm -f /tmp/eos_qemu_asm.log
    timeout 2 qemu-system-arm -M "$MACHINE" -display none -monitor none -serial null \
        -kernel "$ELF" -d in_asm -D /tmp/eos_qemu_asm.log >/dev/null 2>&1 || true
    if [ -s /tmp/eos_qemu_asm.log ]; then
        awk '
            /^IN:/ { n++; buf[n] = $0; next }
            { if (n > 0) buf[n] = buf[n] "\n" $0 }
            END {
                s = (n > 2) ? n - 2 : 1
                for (i = s; i <= n; i++) printf "%s\n", buf[i]
            }
        ' /tmp/eos_qemu_asm.log | tail -40 | sed 's/^/         /'
        echo "         （共 $(grep -c '^IN:' /tmp/eos_qemu_asm.log 2>/dev/null || echo 0) 个翻译块，全文见 /tmp/eos_qemu_asm.log）"
    else
        echo "         in_asm 无输出（CPU 可能连第一条指令都没执行）"
    fi
}

if [ -f tools/sim/check_boot.py ] && command -v python3 >/dev/null 2>&1; then
    echo ""
    if python3 tools/sim/check_boot.py "$LOG" "${CHECK_ARGS[@]}"; then
        echo "[qemu] PASS：固件被执行，且启动内容自洽"
        exit 0
    fi
    echo "[qemu] FAIL：跑起来了但启动内容有问题（见上面 ✗ 项）"
    # 内容不对 与 完全没有输出 是两件事，后者要额外证据
    if ! grep -qE "Ocean_eOS demo|\[boot\]" "$LOG" 2>/dev/null; then
        diagnose_no_boot
    fi
    exit 1
fi

# 没有 python3 时退回最弱判据，并说明降级
if grep -qE "Ocean_eOS demo|\[boot\]" "$LOG"; then
    echo ""
    echo "[qemu] PASS（降级判据：只查标记，未做内容断言 —— 装 python3 可获完整检查）"
    exit 0
fi

echo ""
echo "[qemu] FAIL：${SECS}s 内没有启动日志（rc=$rc，最后试的机型=$MACHINE）"
echo "       两台 F4 机型都已试过且都是 0 字节输出 —— 这时才该怀疑固件本身"
echo "       （时钟树没起来 / USART1 未初始化 / 链接入口错），不是「机型不支持」。"
diagnose_no_boot
exit 1
exit 1
