/*
 * arch_atomic.h —— Xtensa 指令架构适配：原子操作（ESP32-S3 单核）
 *
 * ESP32-S3 是单核 Xtensa LX7：没有 ARM 的 LDREX/STREX，GCC 的 __atomic_*
 * 在硬件不支持原子指令时会退化成 libatomic 调用（IDF 默认不链）。
 * 单核上「关中断的读改写」就是原子语义，所以这里直接用 rsil 屏蔽可屏蔽中断
 * （PS.INTLEVEL=15）包住整个操作，与 FreeRTOS 临界区同一套硬件机制。
 *
 * 语义与其它 ISA 一致：
 *   inc/dec/or/and 返回操作后的新值；cas 返回比较前的旧值（== expect 表示成功）。
 * 调用点都是很短的计数/位图更新，临界区只有几条指令。
 */

#ifndef ARCH_ATOMIC_H
#define ARCH_ATOMIC_H

#include <stdint.h>

#if defined(__XTENSA__)

static inline uint32_t arch_atomic_inc(volatile uint32_t *p)
{
    uint32_t ps, v;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
    v = *p + 1u;
    *p = v;
    __asm__ volatile ("wsr %0, PS\n\trsync" : : "r"(ps) : "memory");
    return v;
}

static inline uint32_t arch_atomic_dec(volatile uint32_t *p)
{
    uint32_t ps, v;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
    v = *p - 1u;
    *p = v;
    __asm__ volatile ("wsr %0, PS\n\trsync" : : "r"(ps) : "memory");
    return v;
}

static inline uint32_t arch_atomic_or(volatile uint32_t *p, uint32_t v)
{
    uint32_t ps, nv;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
    nv = *p | v;
    *p = nv;
    __asm__ volatile ("wsr %0, PS\n\trsync" : : "r"(ps) : "memory");
    return nv;
}

static inline uint32_t arch_atomic_and(volatile uint32_t *p, uint32_t v)
{
    uint32_t ps, nv;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
    nv = *p & v;
    *p = nv;
    __asm__ volatile ("wsr %0, PS\n\trsync" : : "r"(ps) : "memory");
    return nv;
}

static inline uint32_t arch_atomic_cas(volatile uint32_t *p, uint32_t expect,
                                       uint32_t desired)
{
    uint32_t ps, old;
    __asm__ volatile ("rsil %0, 15" : "=r"(ps) : : "memory");
    old = *p;
    if (old == expect) *p = desired;
    __asm__ volatile ("wsr %0, PS\n\trsync" : : "r"(ps) : "memory");
    return old;
}

#else
#error "arch/xtensa 只能用于 Xtensa 目标（检查 OS_TARGET → arch 映射）"
#endif

#endif /* ARCH_ATOMIC_H */
