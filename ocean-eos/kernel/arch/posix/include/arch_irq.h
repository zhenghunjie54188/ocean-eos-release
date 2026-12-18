/*
 * arch_irq.h —— posix 仿真架构：中断屏蔽退化为内存屏障
 *
 * 主机上没有中断上下文，"关中断"没有可对应物。这里的实现刻意**不做假的互斥**：
 * 返回 0 只是为了让"保存/恢复"的代码形状在主机上也能编过，
 * 真正的互斥由 pthread 负责（KAL 的 posix 端口）。
 *
 * 判据：调用方只有在"主机上不需要这个保护"时才可以调本头（panic、启动早期）。
 */

#ifndef ARCH_IRQ_H
#define ARCH_IRQ_H

#include <stdint.h>

static inline uint32_t arch_irq_save(void)    { return 0u; }
static inline void     arch_irq_restore(uint32_t key) { (void)key; }
static inline void     arch_irq_disable(void) { }
static inline void     arch_irq_enable(void)  { }

/* 主机没有异常上下文：恒 0，与 KAL 的 posix 能力位一致（不假装有 ISR） */
static inline uint32_t arch_isr_active(void)  { return 0u; }

static inline void arch_dsb(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static inline void arch_isb(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static inline void arch_barrier(void) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }

#endif /* ARCH_IRQ_H */
