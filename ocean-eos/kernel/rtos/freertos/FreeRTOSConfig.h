/*
 * FreeRTOSConfig.h —— FreeRTOS 内核配置（A 类改造：只配置，不改上游）
 *
 * 依据 docs/architecture/03-内核层-RTOS统一层OSAL.md §3.4/§3.5 的差异表，
 * 以及 docs/proposals/V0.0.0.0-方案立项报告.md §6.3。
 *
 * 铁律：本文件与 port 层是我们唯一动 FreeRTOS 的地方。
 * 上游源码一个字节都不改（验收项 A5：上游改动 0 个文件）。
 */

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

/* CPU 频率必须与 board.yaml 同源，否则 tick 与真实时钟不一致（风险 R-7） */
#include "board.h"

/* osal_panic 由 kernel/support/security/panic.c 提供；这里只声明，避免把 OSAL 头拖进内核配置 */
void osal_panic(const char *file, int line, const char *expr, const char *msg);

/* ─────────── 调度 ─────────── */
#define configUSE_PREEMPTION                    1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1   /* CM4 有 CLZ；要求优先级 <= 32 */
#define configUSE_TIME_SLICING                  1
#define configUSE_TICKLESS_IDLE                 0
#define configCPU_CLOCK_HZ                      ( (uint32_t)BOARD_CPU_HZ )
#define configTICK_RATE_HZ                      ( (TickType_t)1000 )
#define configMAX_PRIORITIES                    16  /* 必须 >= OSAL_PRIO_MAX */
#define configMINIMAL_STACK_SIZE                ( (uint16_t)128 )   /* 单位：word */
#define configMAX_TASK_NAME_LEN                 16
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_QUEUE_SETS                    0
#define configUSE_APPLICATION_TASK_TAG          0

/* ─────────── 内存：全静态，关闭堆 ─────────── */
#define configSUPPORT_STATIC_ALLOCATION         1
#define configSUPPORT_DYNAMIC_ALLOCATION        0
#define configTOTAL_HEAP_SIZE                   ( (size_t)0 )
#define configAPPLICATION_ALLOCATED_HEAP        0

/* ─────────── 钩子与断言 ─────────── */
#define configUSE_IDLE_HOOK                     0
/* V6-2 / T14 的 ARM 侧实证要一个真 ISR 上下文：vApplicationTickHook 就在 SysTick
 * ISR 里跑（IPSR=15）。只在自检变体开（EOS_ISR_GUARD_SELFTEST=1），正常固件关掉，
 * 免得每 tick 多一次函数调用。见 tests/exam/isr_guard_selftest.c。 */
#if defined(EOS_ISR_GUARD_SELFTEST) && EOS_ISR_GUARD_SELFTEST
#define configUSE_TICK_HOOK                     1
#else
#define configUSE_TICK_HOOK                     0
#endif
#define configCHECK_FOR_STACK_OVERFLOW           2   /* 2 = 含栈填充检验，MCU 必开 */
#define configUSE_MALLOC_FAILED_HOOK            1   /* 动态分配已关，留作兜底 */
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0
#define configASSERT(x)                                                   \
    do { if ((x) == 0) osal_panic(__FILE__, __LINE__, #x, "configASSERT"); } while (0)

/* ─────────── 定时器 ─────────── */
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               ( configMAX_PRIORITIES - 1 )
#define configTIMER_QUEUE_LENGTH                8
#define configTIMER_TASK_STACK_DEPTH            ( 256 )   /* word，必须计入栈预算 */

/* ─────────── 统计与调试 ─────────── */
#define configUSE_TRACE_FACILITY                1   /* 提供 TaskStatus_t / 栈水位 */
/* 必须为 0：它依赖动态分配（vTaskList 需要堆），而我们是全静态。
   osal_thread_stat 用的是 uxTaskGetStackHighWaterMark，不吃这个宏。 */
#define configUSE_STATS_FORMATTING_FUNCTIONS     0
#define configQUEUE_REGISTRY_SIZE               0
#define configRECORD_STACK_HIGH_ADDRESS         1
#define configUSE_LIST_DATA_INTEGRITY_CHECK_BYTES 0

/* ─────────── 中断优先级（Cortex-M4，4 位优先级）─────────── */
/* 数值越大优先级越低。配错的表现是"偶发死机"，属最难查的一类（风险 R-7）。 */
#define configPRIO_BITS                         4
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY         15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY    5
#define configKERNEL_INTERRUPT_PRIORITY \
    ( configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8 - configPRIO_BITS) )
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    ( configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8 - configPRIO_BITS) )

/* ─────────── 可选 API ─────────── */
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xEventGroupSetBitFromISR        1   /* osal_event_set_from_isr 依赖 */
/* 必须为 1：event_groups.h 里 xEventGroupSetBitsFromISR 的守卫是三元条件
   （INCLUDE_xEventGroupSetBitFromISR && configUSE_TIMERS && INCLUDE_xTimerPendFunctionCall），
   少任何一个都会变成"隐式声明"，链接时才炸。 */
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTimerGetTimerDaemonTaskHandle  0
#define INCLUDE_pcTaskGetTaskName               1
#define INCLUDE_eTaskGetState                   1

/* ─────────── 中断入口符号映射（ARM_CM3/CM4/CM4F 端口必需）───────────
 * port.c 里这三个函数用的是 port 自己的名字（vPortSVCHandler / xPortPendSVHandler /
 * xPortSysTickHandler）。启动文件的向量表引用的是 CMSIS 标准名（SVC_Handler 等），
 * 不做映射就是链接期 undefined。
 * 用 #ifndef 守卫：某些版本已在 portmacro.h 里定义，重复定义相同内容也合法。
 */
#ifndef vPortSVCHandler
#define vPortSVCHandler         SVC_Handler
#endif
#ifndef xPortPendSVHandler
#define xPortPendSVHandler      PendSV_Handler
#endif
#ifndef xPortSysTickHandler
#define xPortSysTickHandler     SysTick_Handler
#endif

/* ─────────── 架构相关 ─────────── */
#define configENABLE_FPU                        1   /* Cortex-M4F，用 CM4F port */
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          0
#define configUSE_NEWLIB_REENTRANT              0   /* 避免每个任务一份 newlib 重入块 */

/* ─────────── 断言用到的编译器检查 ─────────── */
#if configMAX_PRIORITIES > 32
#error "configUSE_PORT_OPTIMISED_TASK_SELECTION=1 时 configMAX_PRIORITIES 必须 <= 32"
#endif

#if configMAX_PRIORITIES < 16
#error "configMAX_PRIORITIES 必须 >= OSAL_PRIO_MAX(16)，否则 OSAL 优先级会被截断"
#endif

#endif /* FREERTOS_CONFIG_H */
