/*
 * kal_caps.c —— freertos 端口的「生命周期」实现（osal_init / osal_start / osal_caps）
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

static StaticTask_t g_idle_tcb;
static StackType_t  g_idle_stack[configMINIMAL_STACK_SIZE];

void vApplicationGetIdleTaskMemory(StaticTask_t **ppxIdleTaskTCBBuffer,
                                   StackType_t **ppxIdleTaskStackBuffer,
                                   StackType_t *pulIdleTaskStackSize)
{
    *ppxIdleTaskTCBBuffer   = &g_idle_tcb;
    *ppxIdleTaskStackBuffer = g_idle_stack;
    /* 第三参必须是 StackType_t* 而不是 uint32_t*：ARM 上两者同宽所以能编过，
     * x86-64 上 StackType_t=unsigned long(8B) 会直接类型冲突（T1 才暴露）。 */
    *pulIdleTaskStackSize   = configMINIMAL_STACK_SIZE;
}

#if (configUSE_TIMERS == 1)
static StaticTask_t g_tmr_tcb;
static StackType_t  g_tmr_stack[configTIMER_TASK_STACK_DEPTH];

void vApplicationGetTimerTaskMemory(StaticTask_t **ppxTimerTaskTCBBuffer,
                                    StackType_t **ppxTimerTaskStackBuffer,
                                    StackType_t *pulTimerTaskStackSize)
{
    *ppxTimerTaskTCBBuffer   = &g_tmr_tcb;
    *ppxTimerTaskStackBuffer = g_tmr_stack;
    *pulTimerTaskStackSize   = configTIMER_TASK_STACK_DEPTH;
}
#endif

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

#if defined(EOS_ISR_GUARD_SELFTEST) && EOS_ISR_GUARD_SELFTEST
    /* 探针 B：调度器启动前打一个字节，用于把"调度器起没起来"与"起来后 tick 来没来"
     * 分开（有 B 无 G = 进去了但 tick 没触发；无 B = 卡在 app_init/app_start）。
     * 保留它是有价值的：这两种故障在日志上完全一样，只差这一个字节。
     * 直写 DR 而不用 console_puts —— 后者带 g_console_ready 判断与 TXE 自旋，
     * 在中断上下文里任一处出问题都会静默，反而分不清是哪一层坏了。 */
    *(volatile uint32_t *)0x40011004u = (uint32_t)'B';
#endif

    vTaskStartScheduler();            /* 正常情况下不返回 */
    osal_panic(__FILE__, __LINE__, "vTaskStartScheduler returned", "静态内存不足？");
}

uint32_t osal_caps(void)
{
    return OSAL_CAP_PREEMPT | OSAL_CAP_PRIO | OSAL_CAP_BLOCKING |
           OSAL_CAP_ISR_API | OSAL_CAP_TIMER | OSAL_CAP_STAT;
}

