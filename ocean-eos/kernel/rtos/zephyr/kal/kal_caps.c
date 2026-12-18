/*
 * kal_caps.c —— zephyr 端口的「生命周期」实现（osal_init / osal_start / osal_caps）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include "kal_port_priv.h"

/* ─────────────────────────── 生命周期 ─────────────────────────── */

void app_init(void)  __attribute__((weak));
void app_start(void) __attribute__((weak));

void app_init(void)  {}
void app_start(void) {}

int osal_init(void)
{
    return OSAL_OK;
}

void osal_start(void)
{
    app_init();
    app_start();
    /* Zephyr：内核在 main 之前已经起来，这里只负责把应用钩子跑完 */
}

uint32_t osal_caps(void)
{
    uint32_t c = OSAL_CAP_PREEMPT | OSAL_CAP_PRIO | OSAL_CAP_BLOCKING |
                 OSAL_CAP_ISR_API | OSAL_CAP_TIMER;
#if defined(CONFIG_THREAD_STACK_INFO)
    c |= OSAL_CAP_STAT;
#endif
    return c;
}

