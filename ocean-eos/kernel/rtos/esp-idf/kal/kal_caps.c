/*
 * kal_caps.c —— ESP-IDF 端口的「生命周期」实现
 *
 * 与 ARM freertos 端口的两处差异（见 kal_port_priv.h 文件头）：
 *   1. 不提供 vApplicationGetIdleTaskMemory / vApplicationGetTimerTaskMemory：
 *      IDF 在 CONFIG_FREERTOS_SUPPORT_STATIC_ALLOCATION=y 时自己用静态内存建
 *      idle / timer 任务；我们再定义一次就是重复符号。
 *   2. osal_start() 不启动调度器：IDF 的 app_main 本身已经跑在调度器上。
 *      这里只调用 app_init/app_start 钩子然后返回，让应用入口继续跑完收尾逻辑。
 */

#include "kal_port_priv.h"

/* ─────────────────────────── 生命周期 ─────────────────────────── */

void app_init(void)  __attribute__((weak));
void app_start(void) __attribute__((weak));

void app_init(void)  {}
void app_start(void) {}

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    osal_panic(__FILE__, __LINE__, "stack overflow", pcTaskName);
}

void vApplicationMallocFailedHook(void)
{
    osal_panic(__FILE__, __LINE__, "malloc failed", "动态分配应已关闭");
}

int osal_init(void)
{
    return OSAL_OK;
}

void osal_start(void)
{
    app_init();
    app_start();
    /* 调度器由 ESP-IDF 启动（app_main 运行于 main 任务），这里不能也不能再起一次 */
}

uint32_t osal_caps(void)
{
    return OSAL_CAP_PREEMPT | OSAL_CAP_PRIO | OSAL_CAP_BLOCKING |
           OSAL_CAP_ISR_API | OSAL_CAP_TIMER | OSAL_CAP_STAT;
}
