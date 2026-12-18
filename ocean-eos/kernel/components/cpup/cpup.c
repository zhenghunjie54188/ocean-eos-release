/*
 * cpup.c —— 整机 CPU 占用采样
 *
 * 算法：两次采样之间
 *   busy  = 累计记账周期（eos_cpup_account）+ 调用方提供的忙等增量
 *   total = 两次 cycle_count 之差
 *   pct   = busy * 1000 / total
 *
 * 为什么需要"记账"：裸的周期差只能算"这段代码跑了多久"，分不出忙等与阻塞。
 * 让驱动在忙等里累加周期，是 V0.5 定的方向；V0.6 再接到 arch 的 delay 实现。
 */

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include "cpup.h"
#include "kal.h"
#include "arch_cpup.h"

static uint32_t g_last_cycle;
static uint8_t  g_have_base;
static uint32_t g_accounted;     /* 已记账周期（自上次采样） */

void eos_cpup_init(void)
{
    arch_cycle_enable();
    g_last_cycle = arch_cycle_count();
    g_have_base = 1u;
    g_accounted = 0u;
}

uint8_t eos_cpup_supported(void)
{
    return (uint8_t)ARCH_HAS_CYCLE_COUNTER;
}

void eos_cpup_account(uint32_t cycles)
{
    g_accounted += cycles;
}

int eos_cpup_sample(uint16_t *permille)
{
    if (permille == NULL) return OSAL_E_INVAL;
    if (ARCH_HAS_CYCLE_COUNTER == 0) return OSAL_E_NOSYS;
    if (g_have_base == 0u) {
        g_last_cycle = arch_cycle_count();
        g_have_base = 1u;
        return OSAL_E_STATE;
    }

    uint32_t now = arch_cycle_count();
    uint32_t delta = now - g_last_cycle;      /* 无符号减法自然处理回绕 */

    /* 计数器还没动（采样快于计数器分辨率）：不清账、不推进基准。
       先清零再判 0 会把这一段记账周期白丢，长跑下来占用率会系统性偏低。 */
    if (delta == 0u) return OSAL_E_STATE;

    g_last_cycle = now;
    uint32_t busy = g_accounted;
    g_accounted = 0u;

    uint32_t p = (uint32_t)(((uint64_t)busy * 1000u) / delta);
    if (p > 1000u) p = 1000u;
    *permille = (uint16_t)p;
    return OSAL_OK;
}
