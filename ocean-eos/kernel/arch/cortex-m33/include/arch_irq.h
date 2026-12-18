/*
 * arch_irq.h —— Cortex-M33 指令架构：中断屏蔽与内存屏障（接口就位，未实测）
 *
 * 状态：stub。M33 的 PRIMASK / DSB / ISB 与 M4 同构，代码可以直接用；
 * 但 TrustZone 下**安全侧与非安全侧各有自己的中断状态**，真落地时要分别验证
 * "在非安全侧关中断是否真的挡住了安全侧中断"。所以这里保留接口、标未实测，
 * 而不是照抄 M4 就写"已支持"（R8）。
 */

#ifndef ARCH_IRQ_H
#define ARCH_IRQ_H

#include <stdint.h>

#if defined(__arm__) || defined(__thumb__)

static inline uint32_t arch_irq_save(void)
{
    uint32_t primask;
    __asm volatile ("MRS %0, primask\n\tCPSID i" : "=r" (primask) : : "memory");
    return primask;
}

static inline void arch_irq_restore(uint32_t key)
{
    __asm volatile ("MSR primask, %0" : : "r" (key) : "memory");
}

static inline void arch_irq_disable(void) { __asm volatile ("CPSID i" : : : "memory"); }
static inline void arch_irq_enable(void)  { __asm volatile ("CPSIE i" : : : "memory"); }

static inline uint32_t arch_isr_active(void)
{
    uint32_t ipsr;
    __asm volatile ("MRS %0, ipsr" : "=r" (ipsr));
    return (ipsr != 0u) ? 1u : 0u;
}

static inline void arch_dsb(void) { __asm volatile ("dsb" : : : "memory"); }
static inline void arch_isb(void) { __asm volatile ("isb" : : : "memory"); }
static inline void arch_barrier(void) { arch_dsb(); arch_isb(); }

#else
#error "arch/cortex-m33 只能用于 ARM 目标"
#endif

#endif /* ARCH_IRQ_H */
