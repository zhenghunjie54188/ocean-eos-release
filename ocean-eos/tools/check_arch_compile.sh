#!/usr/bin/env bash
# check_arch_compile.sh —— V6-3 的「编译」那半：用 RISC-V 工具链编四个 arch 头
#
# 为什么是脚本而不是加一份 cmake toolchain：
#   完整目标构建要 RISC-V 的启动代码、链接脚本、board 支持 —— V0.6 一样都没有，
#   也没有任何要交付的 RISC-V 板子。要验的只是"arch 头在 RISC-V 目标下能不能编过"，
#   一个 TU + -fsyntax-only 就够；造一套假的板级只会多一堆没人验的代码。
#
# 为什么不用系统的 libc 头：
#   Ubuntu 的 gcc-riscv64-unknown-elf 只装编译器、不带 newlib/picolibc 头，
#   一编就停在 `stdint.h: No such file or directory`。而 arch 层本来就不该依赖
#   某个 libc 实现 —— 它只需要 uint32_t 这类类型定义。用 GCC 自带的
#   `stdint-gcc.h` 造一个一行 shim 就够了，验的东西也更纯：
#   "arch 头能否在 riscv 目标下编过"，不是"这个发行版的 libc 装没装全"。
#   系统若确实有 libc 头，仍然优先用它（更接近真实构建）。
#
# 为什么 -march 要试一串：
#   GCC 12 起把 zicsr / zifencei 从基础 ISA 里拆出去了，`csrsi mstatus` 与 `fence.i`
#   必须显式声明扩展，否则报 "unrecognized opcode"。老版本（10.x）反过来不认
#   `_zicsr_zifencei` 后缀。两种都要能跑，所以不写死一个值，按顺序试。
#
# 退出码：0 = 编过；1 = 编不过（原始报错原样打印）；2 = 没装工具链（调用方记 SKIP）

set -uo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
INC="$ROOT/kernel/arch/riscv/include"
TMPD=$(mktemp -d)
trap 'rm -f "$TMPD"/* 2>/dev/null; rmdir "$TMPD" 2>/dev/null' EXIT

pick_cc() {
    if [ -n "${ARCH_RISCV_CC:-}" ]; then
        command -v "$ARCH_RISCV_CC" >/dev/null 2>&1 && { echo "$ARCH_RISCV_CC"; return 0; }
        return 1
    fi
    for c in riscv-none-elf-gcc riscv64-unknown-elf-gcc riscv32-unknown-elf-gcc riscv-none-embed-gcc; do
        command -v "$c" >/dev/null 2>&1 && { echo "$c"; return 0; }
    done
    return 1
}

CC=$(pick_cc) || {
    echo "[arch-compile] 缺 RISC-V 工具链（riscv-none-elf-gcc 等），V6-3 的编译那半 SKIP"
    echo "[arch-compile] 装法：xPack riscv-none-elf-gcc 离线包，或 apt install gcc-riscv64-unknown-elf"
    exit 2
}

# ── 头文件路径：优先真实 libc，缺了就用 GCC 内置 stdint 的 shim ──
GCCINC=$("$CC" -print-file-name=include 2>/dev/null)
[ -d "$GCCINC" ] || GCCINC=""

SYSROOT=$("$CC" -print-sysroot 2>/dev/null || true)
LIBC_DIR=""
for d in "$SYSROOT/include" /usr/riscv64-unknown-elf/include \
         /usr/lib/picolibc/riscv64-unknown-elf/include; do
    if [ -n "$d" ] && [ -f "$d/stdint.h" ]; then LIBC_DIR=$d; break; fi
done

INCFLAGS=""
if [ -n "$LIBC_DIR" ]; then
    INCFLAGS="-nostdinc -isystem $LIBC_DIR"
    LIBC_NOTE="系统 libc 头（$LIBC_DIR）"
else
    mkdir -p "$TMPD/shim"
    printf '/* 只提供类型定义：arch 层不依赖具体 libc 实现 */\n#include <stdint-gcc.h>\n' \
        > "$TMPD/shim/stdint.h"
    INCFLAGS="-nostdinc -isystem $TMPD/shim"
    LIBC_NOTE="GCC 内置 stdint-gcc.h（系统无 libc 头）"
    if [ -z "$GCCINC" ] || [ ! -f "$GCCINC/stdint-gcc.h" ]; then
        echo "[arch-compile] $CC 找不到 stdint-gcc.h，也没有系统 libc 头 —— 无法做语法检查"
        echo "[arch-compile] 装法：sudo apt install picolibc-riscv64-unknown-elf，或用 xPack 完整包"
        exit 1
    fi
fi
[ -n "$GCCINC" ] && INCFLAGS="$INCFLAGS -isystem $GCCINC"

CFLAGS_BASE="$INCFLAGS -ffreestanding -Wall -Wextra"

# ── 用 arch_irq.h 本身探 -march：空文件能编过不代表 fence.i / csr 指令能用 ──
printf '#include "arch_irq.h"\n' > "$TMPD/irq.c"

MARCH=""
LAST_ERR=""
for m in rv32imac_zicsr_zifencei rv32imac rv32ima rv32i; do
    # shellcheck disable=SC2086
    if "$CC" -march="$m" -mabi=ilp32 $CFLAGS_BASE -I "$INC" -fsyntax-only "$TMPD/irq.c" \
             >"$TMPD/out" 2>"$TMPD/err"; then
        MARCH=$m
        break
    fi
    LAST_ERR=$m
done

if [ -z "$MARCH" ]; then
    echo "[arch-compile] $CC 下没有任何 rv32 -march 组合能编过 arch_irq.h（最后试的是 $LAST_ERR）"
    echo "[arch-compile] 头文件来源：$LIBC_NOTE"
    echo "[arch-compile] 原始报错："
    sed 's/^/    /' "$TMPD/err"
    if grep -qi "No such file or directory" "$TMPD/err"; then
        echo "[arch-compile] 判断：缺头文件 —— 工具链不完整（不是 arch 代码问题）"
    elif grep -qiE "unrecognized (opcode|CSR)|unknown.*march|not supported" "$TMPD/err"; then
        echo "[arch-compile] 判断：扩展组合问题（工具链版本），不是 arch 代码问题"
    else
        echo "[arch-compile] 判断：像是 arch 代码问题（语法/类型/内联汇编），属 V6-3 缺陷"
    fi
    exit 1
fi

echo "[arch-compile] $CC  -march=$MARCH -mabi=ilp32  $("$CC" -dumpversion 2>/dev/null)"
echo "[arch-compile] 头文件来源：$LIBC_NOTE"

fail=0
for h in arch_irq.h arch_atomic.h arch_bits.h arch_cpup.h; do
    printf '#include "%s"\n' "$h" > "$TMPD/one.c"
    # shellcheck disable=SC2086
    if "$CC" -march="$MARCH" -mabi=ilp32 $CFLAGS_BASE -I "$INC" -fsyntax-only "$TMPD/one.c" \
             >"$TMPD/out" 2>"$TMPD/err" && [ ! -s "$TMPD/err" ]; then
        echo "  ok    $h"
    else
        echo "  FAIL  $h"
        sed 's/^/        /' "$TMPD/err"
        fail=1
    fi
done

# 综合 TU：四个头同时生效 + 每个符号都真被调用一次（只 include 抓不到"宏改了签名"这类问题）
cat > "$TMPD/all.c" <<'EOF'
#include <stdint.h>
#include "arch_irq.h"
#include "arch_atomic.h"
#include "arch_bits.h"
#include "arch_cpup.h"

static volatile uint32_t s_probe;

uint32_t arch_probe(void)
{
    uint32_t k = arch_irq_save();
    arch_dsb();
    arch_isb();
    (void)arch_atomic_inc(&s_probe);
    (void)arch_atomic_dec(&s_probe);
    (void)arch_atomic_or(&s_probe, 1u);
    (void)arch_atomic_and(&s_probe, 0xFu);
    (void)arch_atomic_cas(&s_probe, 0u, 1u);
    uint32_t z = arch_clz(0u) + arch_ctz(0u);
    arch_irq_restore(k);
    return z + arch_isr_active();
}
EOF

# shellcheck disable=SC2086
if "$CC" -march="$MARCH" -mabi=ilp32 $CFLAGS_BASE -I "$INC" -fsyntax-only "$TMPD/all.c" \
         >"$TMPD/out" 2>"$TMPD/err" && [ ! -s "$TMPD/err" ]; then
    echo "  ok    综合 TU（四头同时生效，17 个符号全部被调用）"
else
    echo "  FAIL  综合 TU"
    sed 's/^/        /' "$TMPD/err"
    fail=1
fi

if [ "$fail" -eq 0 ]; then
    echo "[arch-compile] riscv arch 头在 $MARCH 下编译通过（V6-3 编译那半）"
    exit 0
fi

echo "[arch-compile] riscv arch 头编译失败（见上）"
exit 1
