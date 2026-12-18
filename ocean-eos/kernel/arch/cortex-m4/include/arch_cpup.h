/*
 * arch_cpup.h —— Cortex-M4 指令架构适配：周期计数器
 *
 * arch/ 只放**指令架构**层的适配（D-V5-22），不是芯片：M4 的 DWT->CYCCNT
 * 在 STM32F4 / GD32F4 / NRF52 上都一样，改芯片不该动这里。
 * 芯片相关的启动、时钟、链接脚本仍在 board/mcu/<mcu>/。
 *
 * 归属：kernel/arch/cortex-m4，被 kernel/components/cpup 引用（ext 不得反向依赖 driver）。
 */

#ifndef ARCH_CPUP_H
#define ARCH_CPUP_H

#include <stdint.h>

#if defined(__arm__) || defined(__thumb__)
/* DWT 基址固定在 0xE0001000（Cortex-M3/M4/M7 一致），CYCCNT 偏移 0x04。
 * 直接写地址而不引 CMSIS：arch/ 不该为读一个寄存器拉进一份 40 KB 的头文件。 */
#define ARCH_DEMCR      (*(volatile uint32_t *)0xE000EDFCu)
#define ARCH_DWT_CTRL   (*(volatile uint32_t *)0xE0001000u)
#define ARCH_DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)

/* 需先使能计数（DEMCR.TRCENA + DWT_CTRL.CYCCNTENA）。ext/cpup 初始化时调用。 */
static inline void arch_cycle_enable(void)
{
    ARCH_DEMCR |= (1u << 24);        /* DEMCR.TRCENA */
    ARCH_DWT_CYCCNT = 0u;
    ARCH_DWT_CTRL |= (1u << 0);      /* DWT_CTRL.CYCCNTENA */
}

static inline uint32_t arch_cycle_count(void)
{
    return ARCH_DWT_CYCCNT;
}

#define ARCH_HAS_CYCLE_COUNTER 1
#endif

#endif /* ARCH_CPUP_H */
