/*
 * arch_cpup.h —— Xtensa 指令架构适配：周期计数器
 *
 * Xtensa 的 CCOUNT 特殊寄存器即周期计数器（ESP32-S3 上由 CPU 时钟驱动），
 * 读一次是 `rsr aN, ccount`，无需像 Cortex-M 那样先开 DEMCR/DWT。
 * arch_cycle_enable 保留为空实现（接口齐平），计数器上电即在跑。
 *
 * 注意：CCOUNT 是 32 位，240 MHz 下约 17.9 s 回绕一次；cpup 的差值计算已按
 * 无符号回绕处理，不能拿它做长时间绝对时间戳。
 */

#ifndef ARCH_CPUP_H
#define ARCH_CPUP_H

#include <stdint.h>

#if defined(__XTENSA__)

static inline void arch_cycle_enable(void)
{
    /* CCOUNT 常开：无使能位 */
}

static inline uint32_t arch_cycle_count(void)
{
    uint32_t v;
    __asm__ volatile ("rsr %0, ccount" : "=r"(v));
    return v;
}

#define ARCH_HAS_CYCLE_COUNTER 1

#endif

#endif /* ARCH_CPUP_H */
