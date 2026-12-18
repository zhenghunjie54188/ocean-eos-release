/*
 * hdf_delay.c —— 微秒级延时（架构 09 §2.3 的缺口）
 *
 * 为什么必须有这一层：
 *   FreeRTOS / RT-Thread 的延时单位是 tick（1 kHz 下 1 ms）。器件时序里
 *   常见微秒级要求（SPI Flash 写使能后 <10 us 内发命令、I2C 恢复的 9 个时钟、
 *   EEPROM 写周期），用 ms 级延时要么不满足、要么精度差一个量级。
 *
 * 规则（写进头文件，CI 会扫违规）：
 *   < 1 ms  → hdf_udelay：忙等，基于 DWT 周期计数器，禁止 > 1000 us
 *   >= 1 ms → hdf_mdelay：允许调度，内部走 drv_sleep_us（驱动侧 OSAL）
 *
 * 本文件是 HDF 里唯一允许"忙等"的地方，且必须有上界。
 */

#include <stddef.h>

#include "driver_framework.h"
#include "drv_osal.h"      /* 两个分支都要用：udelay 忙等、mdelay 走睡眠 */

#define HDF_UDELAY_MAX_US 1000u

#if defined(__arm__) || defined(__ARM_ARCH) || defined(__ARM_ARCH_7M__)

/* ─────────── Cortex-M：DWT 周期计数器忙等 ───────────
 * 依赖 board 初始化里打开 DWT（CoreDebug->DEMCR |= TRCENA; DWT->CTRL |= CYCCNTENA）。
 * 未打开时退化为空循环，精度差但不会挂死。
 */
#define DWT_CTRL_ADDR   (0xE0001000u)
#define DWT_CYCCNT_ADDR (0xE0001004u)

extern uint32_t SystemCoreClock;

void hdf_udelay(uint32_t us)
{
    if (us == 0) return;
    if (us > HDF_UDELAY_MAX_US) {
        HDF_LOG_W("hdf_udelay(%u) 超过 %u us 上限，已钳位（改用 hdf_mdelay）",
                  (unsigned)us, (unsigned)HDF_UDELAY_MAX_US);
        us = HDF_UDELAY_MAX_US;
    }

    volatile uint32_t *dwt_ctrl   = (volatile uint32_t *)DWT_CTRL_ADDR;
    volatile uint32_t *dwt_cyccnt = (volatile uint32_t *)DWT_CYCCNT_ADDR;

    if ((*dwt_ctrl & 1u) == 0u) {
        /* DWT 未使能：退化。此处不能调用 OS（HDF 不得依赖阻塞语义于 ISR 前置） */
        for (volatile uint32_t i = 0; i < us * 8u; i++) { }
        return;
    }

    uint32_t cycles_per_us = SystemCoreClock / 1000000u;
    if (cycles_per_us == 0) cycles_per_us = 1;

    uint32_t target = us * cycles_per_us;
    uint32_t start  = *dwt_cyccnt;
    while ((uint32_t)(*dwt_cyccnt - start) < target) {
        /* 忙等：这是本层唯一允许的地方 */
    }
}

#else   /* ─────────── host（PC）：交给 OS 睡眠，精度不保证，仅求"能跑通" ─────────── */


void hdf_udelay(uint32_t us)
{
    if (us == 0) return;
    if (us > HDF_UDELAY_MAX_US) {
        HDF_LOG_W("hdf_udelay(%u) 超过 %u us 上限，已钳位（改用 hdf_mdelay）",
                  (unsigned)us, (unsigned)HDF_UDELAY_MAX_US);
        us = HDF_UDELAY_MAX_US;
    }
    (void)drv_sleep_us((uint64_t)us);
}

#endif

void hdf_mdelay(uint32_t ms)
{
    if (ms == 0) return;
    if (ms >= 2u) {
        /* 允许调度：长延时不要占着 CPU 忙等。
           ARM 侧由 osal 的 port 决定底层实现，HDF 只依赖 OSAL，不碰 OS API。 */
        (void)drv_sleep_us((uint64_t)ms * 1000ull);
    } else {
        hdf_udelay(ms * 1000u);
    }
}
