/*
 * arch_irq.h —— Xtensa 指令架构：中断屏蔽与内存屏障
 *
 * 与其它 ISA 相同定位：只给**不能走 KAL 的场合**（panic、启动早期、故障现场），
 * 正常代码用 osal_crit_enter/exit。
 *
 * 实现：Xtensa 用 PS.INTLEVEL 屏蔽中断。
 *   rsil aN, 15  —— 把 INTLEVEL 抬到 15（屏蔽所有可屏蔽中断），旧 PS 写入 aN
 *   wsr aN, PS; rsync —— 恢复旧 PS 并同步流水
 * key 必须原样交给 arch_irq_restore（不要自己算状态），与 ARM 端口语义一致。
 *
 * 关于 arch_isr_active()：Xtensa 没有一条可跨核/跨配置读取的「当前是否在中断」
 * 寄存器（IDF 靠 port_uxInterruptNesting 软件计数）。本函数只服务崩溃早期路径，
 * 这里返回 0（表示"不确定/非中断"）——KAL 的 ISR 判定不走这里，走
 * kernel/rtos/esp-idf/kal/kal_util.c 的 esp_cpu_in_isr()。
 */

#ifndef ARCH_IRQ_H
#define ARCH_IRQ_H

#include <stdint.h>

#if defined(__XTENSA__)

/* 保存并关中断，返回值必须原样交给 arch_irq_restore */
static inline uint32_t arch_irq_save(void)
{
    uint32_t ps;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
    return ps;
}

static inline void arch_irq_restore(uint32_t key)
{
    __asm__ volatile ("wsr %0, PS\n\trsync" : : "r"(key) : "memory");
}

static inline void arch_irq_disable(void)
{
    uint32_t ps;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
}

static inline void arch_irq_enable(void)
{
    uint32_t ps;
    __asm__ volatile ("rsil %0, 0" : "=r"(ps) : : "memory");
}

/* 见文件头：Xtensa 无通用 ISR 状态寄存器，崩溃早期路径按"非中断"处理 */
static inline uint32_t arch_isr_active(void)
{
    return 0u;
}

/* 数据/指令屏障：Xtensa 用 memw（内存序屏障）+ isync（取指同步） */
static inline void arch_dsb(void) { __asm__ volatile ("memw" : : : "memory"); }
static inline void arch_isb(void) { __asm__ volatile ("isync" : : : "memory"); }
static inline void arch_barrier(void) { arch_dsb(); arch_isb(); }

#else
#error "arch/xtensa 只能用于 Xtensa 目标（检查 OS_TARGET → arch 映射）"
#endif

#endif /* ARCH_IRQ_H */
