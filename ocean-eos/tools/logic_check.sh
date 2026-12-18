#!/usr/bin/env bash
#
# logic_check.sh —— 无 OS 的逻辑层自检（任意主机可跑，含 Windows/MinGW）
#
# 解决什么问题：
#   `ctest` 要么需要 POSIX 主机（rtos/posix 端口），要么需要 arm 工具链。
#   而 ext/ utils/ support/ 与 framework 的配置校验**本来就不依赖 OS 实现**，
#   却因为链接目标而只能在 Linux 上验。这条快速道把它们解耦出来：
#   用 tests/host_stub/kal_stub.c 顶上两三个原语，直接编、直接跑。
#
#   它不是 port 一致性验证（那只有 tests/osal_conformance 能做），
#   也不进任何固件目标 —— 桩文件头写得清楚，别扩大它。
#
# 用法：
#   tools/logic_check.sh                # 默认跑两种架构（posix / cortex-m33）
#   tools/logic_check.sh --arch posix   # 只跑一种
#   CC=clang tools/logic_check.sh       # 换编译器
#
# 退出码：0 全绿；1 有用例失败。

set -u

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1

CC=${CC:-gcc}
OUT=${OUT:-${TMPDIR:-/tmp}/eos_logic}
ARCHS="posix cortex-m33"

while [ $# -gt 0 ]; do
    case "$1" in
        --arch) ARCHS="$2"; shift 2 ;;
        *) echo "用法: $0 [--arch posix|cortex-m33|'posix cortex-m33']" >&2; exit 2 ;;
    esac
done

mkdir -p "$OUT" || exit 1

# -Werror=implicit-function-declaration：C99 起隐式声明非法，GCC 默认只 warning。
# 这条必须与 CMakeLists 的 eos_flags 保持一致 —— 否则"本地过、上板炸"。
COMMON="-std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-comment -Werror=implicit-function-declaration"

# -m32 并非所有主机都装得下：它要 32 位 libc 头（Ubuntu 上是 gcc-multilib）。
# 探测**必须带 <stdint.h>**：用空文件探测会误判通过（编译空翻译单元不需要 libc 头），
# 然后后面每个文件都 fatal error: bits/libc-header-start.h —— VM 上就这么翻车的。
# 为什么非要 -m32：ARM 是 ILP32，而 _Static_assert(sizeof(...) <= MEM_BYTES) 在 64 位主机
# 会因指针 8 字节而假失败。拿不到 32 位就明说"未做 ABI 检查"，不假装通过。
M32="-m32"
printf '#include <stdint.h>\n#include <string.h>\nint main(void){uint32_t x=0;return (int)x;}\n' > "$OUT/.m32probe.c"
if ! $CC -m32 -fsyntax-only "$OUT/.m32probe.c" >/dev/null 2>&1; then
    M32=""
    echo "[logic] ⚠ 无 32 位 libc 头，-m32 检查跳过（Ubuntu: sudo apt install gcc-multilib）"
    echo "        受影响：FreeRTOS 后端的 _Static_assert、控制器层、arch 头、ABS 对齐假设"
fi
KAL_INC="-Ikernel/kal/include -Ikernel/utils/include -Ikernel/support/security/include"

STUB="tests/host_stub/kal_stub.c"
EXT_SRC="kernel/components/trace/trace_ring.c kernel/components/diag/fault.c kernel/components/cpup/cpup.c
         kernel/components/backtrace/backtrace.c kernel/utils/err.c kernel/utils/version.c
         kernel/utils/dump.c kernel/support/security/stack_guard.c"

fails=0

# ── 1. 配置校验（只依赖框架头，连 KAL 都不需要）──
echo "[logic] 配置校验（test_config）"
if $CC $COMMON -Idriver/framework/include -Idriver/hdi/include -Idriver/pal/include \
       -Idriver/adapter/osal/include \
       tests/driver/test_config.c driver/framework/core/config/config.c \
       -o "$OUT/config_test" 2>&1; then
    "$OUT/config_test" || fails=$((fails+1))
else
    echo "  BUILD FAIL（config_test）"; fails=$((fails+1))
fi

# ── 2. 框架小工具（环形缓冲 / 有界字符串，纯逻辑无依赖）──
echo "[logic] 框架小工具（test_fw_utils）"
if $CC $COMMON -Idriver/framework/include \
       tests/driver/test_fw_utils.c driver/framework/utils/hdf_util.c \
       -o "$OUT/fw_utils_test" 2>&1; then
    "$OUT/fw_utils_test" || fails=$((fails+1))
else
    echo "  BUILD FAIL（fw_utils_test）"; fails=$((fails+1))
fi

# ── 3. 注册表三分语义（device / driver / host + probe + 回滚）──
# 拆 registry.c 的最大风险是"语义悄悄变了"，而不是编译错。这条用例直接按表断言，
# 不经过总线与寄存器，因此可以在任何主机上跑。
echo "[logic] 注册表语义（test_registry）"
FW_SRC="driver/framework/core/driver/driver_registry.c
        driver/framework/core/device/device_registry.c
        driver/framework/core/host/host_registry.c
        driver/framework/core/host/devmgr.c
        driver/framework/core/manager/device_tree.c
        driver/framework/core/service/service.c
        driver/framework/utils/log.c"
if $CC $COMMON -DEOS_REGISTRY_LOGICTEST \
       -Idriver/framework/include -Idriver/hdi/include -Idriver/pal/include \
       -Idriver/adapter/osal/include -Idriver/framework/core \
       tests/driver/test_registry.c tests/host_stub/drv_osal_stub.c $FW_SRC \
       -o "$OUT/registry_test" 2>&1; then
    "$OUT/registry_test" >/dev/null 2>&1 || { "$OUT/registry_test"; fails=$((fails+1)); }
    echo "  registry: OK"
else
    echo "  BUILD FAIL（registry_test）"; fails=$((fails+1))
fi

# ── 4. 扩展与支撑（每种架构各跑一遍：有无周期计数器两条路径）──
for arch in $ARCHS; do
    echo "[logic] 扩展/支撑（test_ext @ arch=$arch）"
    incs="$KAL_INC -Ikernel/arch/$arch/include
          -Ikernel/components/diag/include -Ikernel/components/trace/include
          -Ikernel/components/cpup/include -Ikernel/components/backtrace/include"
    # shellcheck disable=SC2086
    if $CC $COMMON $incs tests/kernel/test_ext.c $STUB $EXT_SRC -o "$OUT/ext_$arch" 2>&1; then
        "$OUT/ext_$arch" || fails=$((fails+1))
    else
        echo "  BUILD FAIL（ext @ $arch）"; fails=$((fails+1))
    fi
done

# ── 5. FreeRTOS 头下的语法检查（不需要 ARM 工具链）──
# 原生后端与 freertos 的 KAL 实现只在 OS_TARGET=freertos 时被编，平时没人看得见。
# 它们的头依赖（FreeRTOS.h/portmacro.h）与架构无关，因此可以在主机上做 -fsyntax-only：
# 一个笔误、一个漏包含，都能在这层抓到，而不必等到有板子。
FRT=third_party/freertos/FreeRTOS-Kernel
if [ -f "$FRT/include/FreeRTOS.h" ]; then
    echo "[logic] FreeRTOS 头语法检查（drv_osal_freertos + rtos/freertos/kal 的 6 个 TU）"
    frt_inc="-I$FRT/include -I$FRT/portable/GCC/ARM_CM4F -Ikernel/rtos/freertos -Iboard/gen"
    # $M32：让 sizeof 按 32 位指针算，与 ARM（ILP32）一致。
    # 拿不到时后端里的 _Static_assert 会被 __SIZEOF_POINTER__ 守卫跳过（不误报，但也不检查）。
    frt_abi="$M32"
    # KAL 实现已按能力域拆成 5 个 TU（V0.5），逐个查
    for src in driver/adapter/osal/freertos/drv_osal_freertos.c \
               kernel/rtos/freertos/kal/kal_util.c \
               kernel/rtos/freertos/kal/kal_caps.c \
               kernel/rtos/freertos/kal/kal_thread.c \
               kernel/rtos/freertos/kal/kal_sync.c \
               kernel/rtos/freertos/kal/kal_ipc.c \
               kernel/rtos/freertos/kal/kal_time.c; do
        # shellcheck disable=SC2086
        if $CC $COMMON $frt_abi -fsyntax-only $frt_inc -Idriver/adapter/osal/include -Ikernel/kal/include \
               "$src" 2>"$OUT/frt.log"; then
            echo "  $src: OK"
        else
            head -10 "$OUT/frt.log"; fails=$((fails+1))
        fi
    done
    # 薄壳模式：把 5 个 TU 拉进**同一个翻译单元**（freertos_posix 目标就是这么编的）。
    # 这条最初漏了，结果 VM 上才炸出 static inline 重复定义（kal_port_priv.h 缺守卫）：
    # 本地每个 TU 单独编都过，合起来编才过不去 —— 正是"检查覆盖不到的地方"。
    POSIX_PORT="$FRT/portable/ThirdParty/GCC/Posix"
    if [ -f "$POSIX_PORT/port.c" ]; then
        echo "[logic] 薄壳模式（5 个 TU 并入一个翻译单元，= freertos_posix 的编法）"
        # shellcheck disable=SC2086
        if $CC $COMMON -fsyntax-only -D__unix__ \
               -I"$FRT/include" -I"$POSIX_PORT" -I"$POSIX_PORT/utils" \
               -Ikernel/rtos/freertos/port/posix -Iboard/gen -Ikernel/kal/include \
               kernel/rtos/freertos/port/posix/kal_port.c 2>"$OUT/shell.log"; then
            echo "  kal_port.c（薄壳）: OK"
        else
            echo "  kal_port.c（薄壳）: FAIL"; head -10 "$OUT/shell.log"; fails=$((fails+1))
        fi
    fi
else
    echo "[logic] FreeRTOS 源码不在（submodule 未 init）—— 跳过该组"
fi

# ── 6. posix 端口的语法检查（MinGW 自带 winpthreads，定义 __unix__ 即可）──
# 真跑要 Linux（pthread 语义），但"能不能编过"在 Windows 上就能查 ——
# 拆 5 个 TU 之后这一条尤其重要：符号集合对不对，先在这里看。
if $CC -x c -E -dM - </dev/null >/dev/null 2>&1; then
    echo "[logic] posix 端口语法检查（kal 5 个 TU，-D__unix__）"
    posix_ok=1
    for src in kernel/rtos/posix/kal/kal_*.c; do
        if ! $CC $COMMON -fsyntax-only -D__unix__ -Ikernel/kal/include "$src" 2>"$OUT/posix.log"; then
            echo "  $src: FAIL"; head -6 "$OUT/posix.log"; posix_ok=0
        fi
    done
    [ "$posix_ok" -eq 1 ] && echo "  posix: kal_*.c 全部通过（含 util）" || fails=$((fails+1))
fi

# ── 7. 控制器层（上板固件的核心，但平时只有 ARM 工具链能碰）──
# stm32f4 的 *_ll.c 刻意不引 CMSIS（自己写寄存器地址），只 include driver_pal.h 契约，
# 所以主机上也能查。用 -m32：uint32_t 地址转指针在 64 位主机上会报 -Wint-to-pointer-cast，
# 那是 ABI 差异不是代码问题；32 位指针与 ARM 一致。
echo "[logic] 芯片支持与控制器（board/mcu/stm32f4 + driver/controller/stm32f4，-m32）"
ctl_inc="-Idriver/framework/include -Idriver/hdi/include -Idriver/pal/include \
         -Idriver/adapter/osal/include -Ikernel/kal/include -Iboard/gen $M32"
ctl_ok=1
# 启动链路的全部 C 代码都在这一组：SystemInit 的时钟树、USART1 控制台、两个控制器。
# 它们只在 ARM 目标里编，平时连 `-fsyntax-only` 都轮不到 —— 而这正是"上板第一件事就跑它"的代码。
for src in board/mcu/stm32f4/system_stm32f4.c board/mcu/stm32f4/console.c \
           driver/controller/stm32f4/*.c; do
    [ -f "$src" ] || continue
    # shellcheck disable=SC2086
    if $CC $COMMON -fsyntax-only $ctl_inc "$src" 2>"$OUT/ctl.log"; then
        echo "  $(basename "$src"): OK"
    else
        echo "  $(basename "$src"): FAIL"; head -6 "$OUT/ctl.log"; ctl_ok=0
    fi
done
[ "$ctl_ok" -eq 1 ] || fails=$((fails+1))

# ── 8. arch 头自检（每个 ISA 至少被编过一次）──
# 这些头平时只在对应目标里被包含：posix 目标永远看不到 cortex-m4 的内联函数。
# 一个宏拼错、一个函数签名不一致，要等到有 ARM 工具链才发现。
# 局限必须写清：`__asm` 字符串里的助记符主机 gcc 不校验，汇编正确性仍要靠 ARM 工具链。
echo "[logic] arch 头自检（arch_cpup.h + arch_irq.h，4 个 ISA）"
probe="$OUT/archprobe.c"
printf '#include "arch_cpup.h"\n#include "arch_irq.h"\nint main(void) { arch_irq_disable(); return 0; }\n' > "$probe"
for isa in posix riscv; do
    if $CC $COMMON -fsyntax-only -Ikernel/arch/$isa/include "$probe" 2>"$OUT/arch_$isa.log"; then
        echo "  $isa: OK"
    else
        echo "  $isa: FAIL"; head -5 "$OUT/arch_$isa.log"; fails=$((fails+1))
    fi
done
for isa in cortex-m4 cortex-m33; do
    # -D__arm__ 只为骗过"只能用于 ARM 目标"的 #error 守卫；-m32 让指针宽度与 ARM 一致
    if $CC $COMMON -fsyntax-only $M32 -D__arm__ -D__thumb__ -Ikernel/arch/$isa/include \
           "$probe" 2>"$OUT/arch_$isa.log"; then
        echo "  $isa: OK（C 语法层；汇编助记符未校验）"
    else
        echo "  $isa: FAIL"; head -5 "$OUT/arch_$isa.log"; fails=$((fails+1))
    fi
done

# ── 9. 工具自测 ──
# 断言器本身也要有测试：没有的话它会安静地坏掉，然后"全绿"变成一句空话。
if [ -f tools/sim/check_boot.py ] && command -v python3 >/dev/null 2>&1; then
    echo "[logic] 工具自测（check_boot --selftest：good/bad/empty 三态）"
    if python3 tools/sim/check_boot.py --selftest >"$OUT/bootcheck.log" 2>&1; then
        echo "  check_boot: OK"
    else
        tail -8 "$OUT/bootcheck.log"; fails=$((fails+1))
    fi
fi

# check_dups 的判据（ELF 份数 vs 源码定义数）是本文件之外最容易悄悄写错的一条：
# 上一版 `uniq -d | wc -l` 把 27 组同名 static 全算成"重复收录"，永远为真。
# 自测里三件事必须分开：同源多份（正常）/ 源码复制粘贴（正常）/ 真重复（异常）。
if [ -f tools/check_dups.py ] && command -v python3 >/dev/null 2>&1; then
    echo "[logic] 工具自测（check_dups --selftest：同源/复制粘贴/真重复三态）"
    if python3 tools/check_dups.py --selftest >"$OUT/dupcheck.log" 2>&1; then
        echo "  check_dups: OK"
    else
        tail -8 "$OUT/dupcheck.log"; fails=$((fails+1))
    fi
fi

echo
if [ "$fails" -eq 0 ]; then
    echo "[logic] 全部通过（产物在 $OUT，桩不入固件）"
    exit 0
fi
echo "[logic] $fails 组失败"
exit 1
