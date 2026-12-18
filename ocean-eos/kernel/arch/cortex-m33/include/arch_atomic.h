/*
 * arch_atomic.h —— Cortex-M33 指令架构适配：原子操作
 *
 * 实现：GCC __atomic_* 内建，-mcpu=cortex-m33 下编译为 LDREX/STREX 独占访问。
 * 与 M4 同构，可直接复用。TrustZone 注意：原子性保证的是**单拷贝原子**，
 * 安全侧与非安全侧对同一共享内存的可见性仍受 SAU/MPU 属性约束，真落地时
 * 需在两侧各验一次（与 arch_irq.h 同一口径，R8）。
 */

#ifndef ARCH_ATOMIC_H
#define ARCH_ATOMIC_H

#include <stdint.h>

static inline uint32_t arch_atomic_inc(volatile uint32_t *p)
{
    return __atomic_add_fetch(p, 1u, __ATOMIC_SEQ_CST);
}

static inline uint32_t arch_atomic_dec(volatile uint32_t *p)
{
    return __atomic_sub_fetch(p, 1u, __ATOMIC_SEQ_CST);
}

static inline uint32_t arch_atomic_or(volatile uint32_t *p, uint32_t v)
{
    return __atomic_or_fetch(p, v, __ATOMIC_SEQ_CST);
}

static inline uint32_t arch_atomic_and(volatile uint32_t *p, uint32_t v)
{
    return __atomic_and_fetch(p, v, __ATOMIC_SEQ_CST);
}

static inline uint32_t arch_atomic_cas(volatile uint32_t *p, uint32_t expect,
                                       uint32_t desired)
{
    uint32_t e = expect;
    __atomic_compare_exchange_n(p, &e, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return e;
}

#endif /* ARCH_ATOMIC_H */
