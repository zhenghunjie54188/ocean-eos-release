/*
 * arch_cpup.h —— posix 仿真架构适配：周期计数用单调时钟
 *
 * 为什么 posix 也是一个 "arch"：指令架构轴上，PC 的"架构"就是 posix + 标准 C。
 * 它和 rtos/posix（内核侧 KAL 实现）不是一回事：一个提供时间基准，
 * 一个提供线程/同步原语。
 */

#ifndef ARCH_CPUP_H
#define ARCH_CPUP_H

#include <stdint.h>
#include <time.h>

static inline void arch_cycle_enable(void) { /* 无需使能 */ }

static inline uint32_t arch_cycle_count(void)
{
    struct timespec ts;
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    /* 用**纳秒**而不是微秒：cpup 在毫秒级窗口里比较增量，微秒粒度会让
       "两次采样同值"（delta=0）频繁出现，采样就退化成 STATE。1 GHz 下 32 位
       约 4.3 s 回绕，cpup 只做增量比较，回绕由无符号减法自然处理。 */
    return (uint32_t)(((uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec));
}

#define ARCH_HAS_CYCLE_COUNTER 1

#endif /* ARCH_CPUP_H */
