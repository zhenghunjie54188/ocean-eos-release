/*
 * arch_irq.h —— RISC-V 指令架构：中断屏蔽与内存屏障
 *
 * 状态（V0.6 收口，V6-3）：
 *   - 在 **RISC-V 工具链**（`__riscv` 已定义）下，本文件提供 **M 态真实实现**：
 *     关中断 = 清/置 mstatus.MIE，按 RISC-V Privileged Spec §3.1.6 编写。
 *   - 在**其他架构**（本机 x86 语法检查、CI 的跨架构头自检）下退化为占位，
 *     并置 `ARCH_RISCV_IRQ_IMPLEMENTED 0` —— 让"头文件能被任意编译器解析"
 *     与"实现是真的"两件事不再互相绑架。V0.5 用单一宏表达，二者只能取一个。
 *
 * 验证状态（2026-12-06，R8 分开写：编过 ≠ 跑对）：
 *   ✅ **已编译验证**：riscv64-unknown-elf-gcc 10.2.0，`-march=rv32imac -mabi=ilp32`，
 *      经 `tools/check_arch_compile.sh`（verify S1j）：本文件 + arch_atomic/bits/cpup
 *      逐个 `-fsyntax-only` 通过，外加一个"17 个符号全被调用"的综合 TU 也通过。
 *      头文件来源：GCC 内置 `stdint-gcc.h`（该发行版未带 newlib 头，与 arch 层无关）。
 *   ❌ **未上硬件**：没有任何 RISC-V 板子上跑过。编译通过只证明指令编码与 C 语义成立，
 *      **不证明运行期行为正确** —— 中断嵌套、mstatus 现场保存、PLIC 优先级这些
 *      仍待真实目标验证。真落地第一件事：在 riscv 板上跑 test_ext 的 arch_irq 用例。
 *      asm 按 GCC 伪指令规范（csrr/csrw/csrsi/csrci）书写，语义对照 Privileged Spec 逐条核对。
 *
 * 语义差异（不要照抄 ARM 的假设）：
 *   - 关中断是清 mstatus.MIE（M 态）或 sstatus.SIE（S 态）；本文件只做 **M 态**。
 *   - 中断控制器是 PLIC/CLINT，不是 NVIC：**屏蔽某一路**与**全局关中断**是两件事，
 *     arch_irq_save 只管后者。
 *   - fence 有粒度（fence rw,rw / fence.i），不是笼统一条 dsb+isb。
 */

#ifndef ARCH_IRQ_H
#define ARCH_IRQ_H

#include <stdint.h>

#if defined(__riscv) && (__riscv_xlen == 32 || __riscv_xlen == 64)

#define ARCH_RISCV_IRQ_IMPLEMENTED 1

/* mstatus.MIE 是 bit 3（Privileged Spec §3.1.6.1） */
#define ARCH_RISCV_MSTATUS_MIE (1u << 3)

/* 保存并关中断：返回进入前的 mstatus，供 restore 判断 MIE 原值。 */
static inline uint32_t arch_irq_save(void)
{
    uint32_t old;
    __asm volatile ("csrr %0, mstatus" : "=r"(old) :: "memory");
    __asm volatile ("csrci mstatus, 8" ::: "memory");   /* 8 = MIE 位掩码 */
    return old;
}

/* 按 key 里记录的 MIE 恢复。只动 MIE，不整体回写 mstatus ——
 * 整体回写会覆盖中断期间被硬件改动的位（MPP/MPIE）。 */
static inline void arch_irq_restore(uint32_t key)
{
    if ((key & ARCH_RISCV_MSTATUS_MIE) != 0u) {
        __asm volatile ("csrsi mstatus, 8" ::: "memory");
    } else {
        __asm volatile ("csrci mstatus, 8" ::: "memory");
    }
}

static inline void arch_irq_disable(void)
{
    __asm volatile ("csrci mstatus, 8" ::: "memory");
}

static inline void arch_irq_enable(void)
{
    __asm volatile ("csrsi mstatus, 8" ::: "memory");
}

/* 是否在中断上下文中：mcause 最高位是 Interrupt 标志（Spec §3.1.16）。
 * 注意：**只在中断处理函数内部可靠** —— 普通代码里 mcause 是"上一次异常/中断"的残留。 */
static inline uint32_t arch_isr_active(void)
{
    unsigned long mcause = 0u;
    __asm volatile ("csrr %0, mcause" : "=r"(mcause) :: "memory");
    return (uint32_t)((mcause >> (__riscv_xlen - 1)) & 1u);
}

/* fence rw,rw —— 数据访存全序；fence.i 是指令流，需编译器支持时另加 */
static inline void arch_dsb(void) { __asm volatile ("fence rw, rw" : : : "memory"); }
static inline void arch_isb(void) { __asm volatile ("fence.i"     : : : "memory"); }
static inline void arch_barrier(void) { arch_dsb(); }

#else   /* 非 RISC-V 编译器：占位，仅供头文件可解析与跨架构自检 */

#define ARCH_RISCV_IRQ_IMPLEMENTED 0   /* 0 = 占位，不要据此宣称支持 */

static inline uint32_t arch_irq_save(void)            { return 0u; }
static inline void     arch_irq_restore(uint32_t key) { (void)key; }
static inline void     arch_irq_disable(void)         { }
static inline void     arch_irq_enable(void)          { }
static inline uint32_t arch_isr_active(void)          { return 0u; }

/* 跨架构自检时不能写 riscv 指令，否则 x86 汇编器直接报错 */
static inline void arch_dsb(void) { }
static inline void arch_isb(void) { }
static inline void arch_barrier(void) { }

#endif  /* __riscv */

#endif /* ARCH_IRQ_H */
