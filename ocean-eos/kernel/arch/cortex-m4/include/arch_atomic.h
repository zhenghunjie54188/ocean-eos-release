/*
 * arch_atomic.h —— Cortex-M4 指令架构适配：原子操作
 *
 * 实现：GCC __atomic_* 内建，-mcpu=cortex-m4 下编译为 LDREX/STREX 独占访问。
 * 不用"关中断"版本：原子读改写不阻塞调度，ISR 内同样安全。
 * 语义：inc/dec/or/and 返回**操作后的新值**；cas 返回 compare 前的旧值
 *       （== expect 表示成功）。用途：KAL 引用计数、跨线程/ISR 的计数器。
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
