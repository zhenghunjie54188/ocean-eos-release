/*
 * kal_caps.c —— posix 端口的「生命周期」实现（osal_init / osal_start / osal_caps）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include "kal_port_priv.h"

/* ─────────────────────────── 生命周期 ─────────────────────────── */

int osal_init(void)
{
    return OSAL_OK;
}

/* 外部提供：由 port 在 app_start() 后调用 */
void app_init(void)  __attribute__((weak));
void app_start(void) __attribute__((weak));

void app_init(void)  {}
void app_start(void) {}

void osal_start(void)
{
    app_init();
    app_start();
    /* native：不阻塞，调用者自己继续（或结束进程） */
}

uint32_t osal_caps(void)
{
    /* 无 PRIO（SCHED_OTHER）、无 ISR_API；其余可用 */
    return OSAL_CAP_PREEMPT | OSAL_CAP_BLOCKING | OSAL_CAP_TIMER | OSAL_CAP_STAT;
}

