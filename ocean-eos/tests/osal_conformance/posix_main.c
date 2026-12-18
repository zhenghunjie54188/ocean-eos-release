/*
 * posix_main.c —— freertos_posix 上的用例入口（V0.1 T1）
 *
 * 为什么需要这个文件：
 *   现有 tests/osal_conformance/test_osal.c 的 main() 在**没有启动调度器**的
 *   情况下直接跑 10 项用例。这在 native 端口下成立（线程就是 pthread，
 *   创建即运行），但在 FreeRTOS 下不成立——不调 vTaskStartScheduler()，
 *   任何 xTaskCreateStatic 出来的任务都不会跑，用例 T1/T2 里
 *   osal_sem_wait() 会一直等到超时。
 *
 *   因此这里提供真正的 main()：建一条任务 → 启动调度器 → 在任务上下文里
 *   跑同一份用例。用例文件本身一字不改（靠 CMake 把它的 main 改名，
 *   见 tests/CMakeLists.txt），保证两个端口跑的是**同一份用例**。
 *
 * 打印约束（POSIX 端口明确要求）：stdio 只能由单一线程调用，否则内核在
 * 持有 pthread 内部锁时切换任务会死锁。用例全部由下面这条任务串行驱动，
 * 满足该约束。
 */

#include <stdio.h>
#include <stdlib.h>

#include "FreeRTOS.h"
#include "task.h"

/* 由 test_osal.c 改名而来（-Dmain=eos_conformance_run） */
extern int eos_conformance_run(void);

static StaticTask_t g_conf_tcb;
static StackType_t  g_conf_stack[configMINIMAL_STACK_SIZE * 2];

static void conf_task(void *arg)
{
    (void)arg;
    int rc = eos_conformance_run();
    fflush(stdout);
    /* 用例跑完就结束进程：POSIX 端口不提供"有序停机"的语义，
       从任务里 exit 是这台"假板子"的复位动作。 */
    exit(rc);
}

int main(void)
{
    TaskHandle_t h = xTaskCreateStatic(conf_task, "conf",
                                       (uint32_t)(sizeof(g_conf_stack) / sizeof(g_conf_stack[0])),
                                       NULL, 1, g_conf_stack, &g_conf_tcb);
    if (h == NULL) {
        printf("freertos_posix: 用例任务创建失败（静态内存不足）\n");
        return 2;
    }

    vTaskStartScheduler();          /* 正常情况下不返回 */

    printf("freertos_posix: vTaskStartScheduler 意外返回\n");
    return 2;
}
