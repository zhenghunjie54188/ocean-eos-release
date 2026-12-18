/*
 * arch_atomic.h —— RISC-V 指令架构适配：原子操作
 *
 * 实现：GCC __atomic_* 内建，-march=rv32i 下编译为 AMOSWAP/AMOADD 等 A 扩展指令；
 * 未启用 A 扩展时 GCC 会退化为 lr/sc（加载保留/条件存储）序列。两种都满足
 * "原子读改写不阻塞调度、ISR 安全"。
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
