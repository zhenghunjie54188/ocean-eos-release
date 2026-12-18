/*
 * arch_irq.h —— Cortex-M4 指令架构：中断屏蔽与内存屏障
 *
 * arch/ 只放**指令架构**层的东西（D-V5-22）：M4 的 PRIMASK / DSB / ISB 在
 * STM32F4、GD32F4、NRF52 上都一样，换芯片不该动这里。
 *
 * 与 KAL 的关系（重要）：
 *   正常代码用 `osal_crit_enter/exit`（KAL，可移植、可嵌套、带语义）。
 *   本头给**不能走 KAL 的场合**：panic 路径、HardFault 处理、还没有 RTOS 的启动早期。
 *   在这两处用 KAL 会让"崩溃处理依赖一个可能已经坏掉的调度器"。
 */

#ifndef ARCH_IRQ_H
#define ARCH_IRQ_H

#include <stdint.h>

#if defined(__arm__) || defined(__thumb__)

/* 保存并关中断，返回值必须原样交给 arch_irq_restore（不要自己算状态） */
static inline uint32_t arch_irq_save(void)
{
    uint32_t primask;
    __asm volatile ("MRS %0, primask\n\t"
                    "CPSID i"
                    : "=r" (primask) : : "memory");
    return primask;
}

static inline void arch_irq_restore(uint32_t key)
{
    __asm volatile ("MSR primask, %0" : : "r" (key) : "memory");
}

static inline void arch_irq_disable(void)
{
    __asm volatile ("CPSID i" : : : "memory");
}

static inline void arch_irq_enable(void)
{
    __asm volatile ("CPSIE i" : : : "memory");
}

/* 当前是否在异常/中断上下文：IPSR != 0 */
static inline uint32_t arch_isr_active(void)
{
    uint32_t ipsr;
    __asm volatile ("MRS %0, ipsr" : "=r" (ipsr));
    return (ipsr != 0u) ? 1u : 0u;
}

/* 数据同步屏障 / 指令同步屏障：跨外设寄存器与自修改代码时必须 */
static inline void arch_dsb(void) { __asm volatile ("dsb" : : : "memory"); }
static inline void arch_isb(void) { __asm volatile ("isb" : : : "memory"); }
static inline void arch_barrier(void) { arch_dsb(); arch_isb(); }

#else
#error "arch/cortex-m4 只能用于 ARM 目标（检查 OS_TARGET → arch 映射）"
#endif

#endif /* ARCH_IRQ_H */
