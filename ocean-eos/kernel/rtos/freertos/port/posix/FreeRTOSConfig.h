/*
 * FreeRTOSConfig.h —— freertos_posix（V0.1 T1）
 *
 * 与 config/freertos/FreeRTOSConfig.h 的关系：
 *   **同一份内核，两份配置**。差异全部来自"板子 vs POSIX 主机"，不是功能差异。
 *   凡是与硬件相关的项（CPU 频率、SysTick、NVIC 优先级、CM4 的 CLZ 优化、
 *   栈溢出填充检查）在这里都必须换掉，否则不是编不过就是量出来的是假数据。
 *
 * 铁律（沿用）：本文件与 port 层是我们唯一动 FreeRTOS 的地方，
 * 上游源码一个字节都不改（验收项 A5：上游改动 0 个文件）。
 *
 * 依据：docs/proposals/V0.1.0.0-软件强化立项报告.md §4.1 方案 A。
 */

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>

/* osal_panic 由 kernel/support/security/panic.c 提供；只声明，不把 OSAL 头拖进内核配置 */
void osal_panic(const char *file, int line, const char *expr, const char *msg);

/* ─────────── 调度 ─────────── */
#define configUSE_PREEMPTION                     1
/* 必须为 0：ARM 版靠 CM4 的 CLZ 指令选下一个任务，POSIX 端口没有这条指令，
   关掉后走通用遍历实现——这只影响"怎么选"，不影响"选谁"。 */
#define configUSE_PORT_OPTIMISED_TASK_SELECTION  0
#define configUSE_TIME_SLICING                   1
#define configUSE_TICKLESS_IDLE                  0
/* POSIX 端口的 tick 由 SIGALRM 提供，不使用该值；定义它只为满足
   tasks.c/queue.c 里的编译期引用。 */
#define configCPU_CLOCK_HZ                       ( (uint32_t)1000000 )
#define configTICK_RATE_HZ                       ( (TickType_t)1000 )
#define configMAX_PRIORITIES                     16  /* 必须 >= OSAL_PRIO_MAX */
/* 单位：word（host 上 1 word = 8 字节）。
 *
 * 为什么是 128（与上板同值）而不是更大：
 *   POSIX 端口的任务栈由 pthread 自己分配（pxPortInitialiseStack 只用我们给的
 *   buffer 存 Thread_t，不拿它当执行栈），所以这个值只决定"静态 buffer 有多大"
 *   以及 tasks.c 的下限钳位。设成 2048 会让 T2 的 3000 字节用例被顶到 16 KB，
 *   "剩余量 ≤ 请求值"的断言就永远不成立——那是配置把用例害死，不是用例错。 */
#define configMINIMAL_STACK_SIZE                 ( (uint16_t)128 )
#define configMAX_TASK_NAME_LEN                  16
#define configUSE_16_BIT_TICKS                   0
#define configIDLE_SHOULD_YIELD                  1
#define configUSE_TASK_NOTIFICATIONS             1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES    1
#define configUSE_MUTEXES                        1
#define configUSE_RECURSIVE_MUTEXES              0
#define configUSE_COUNTING_SEMAPHORES            1
#define configUSE_QUEUE_SETS                     0
#define configUSE_APPLICATION_TASK_TAG           0

/* ─────────── 内存：与上板一致，全静态、关闭堆 ───────────
   与上板保持同构很重要：若这里偷偷开行动态分配，就等于在验另一套内存模型。 */
#define configSUPPORT_STATIC_ALLOCATION          1
#define configSUPPORT_DYNAMIC_ALLOCATION         0
#define configTOTAL_HEAP_SIZE                    ( (size_t)0 )
#define configAPPLICATION_ALLOCATED_HEAP         0

/* ─────────── 钩子与断言 ─────────── */
#define configUSE_IDLE_HOOK                      0
#define configUSE_TICK_HOOK                      0
/* 必须为 0：2 = 往栈里填 0xA5 再查水位，POSIX 端口的任务栈由 pthread 管，
   填了也查不到（portHAS_STACK_OVERFLOW_CHECKING 走的是另一条路径）。
   host 上查不出栈溢出，这一点必须在报告里写明，不能当成"已验证"。 */
#define configCHECK_FOR_STACK_OVERFLOW            0
#define configUSE_MALLOC_FAILED_HOOK             1
#define configUSE_DAEMON_TASK_STARTUP_HOOK       0
#define configASSERT(x)                                                    \
    do { if ((x) == 0) osal_panic(__FILE__, __LINE__, #x, "configASSERT"); } while (0)

/* ─────────── 定时器 ─────────── */
#define configUSE_TIMERS                         1
#define configTIMER_TASK_PRIORITY                ( configMAX_PRIORITIES - 1 )
#define configTIMER_QUEUE_LENGTH                 8
#define configTIMER_TASK_STACK_DEPTH             ( 2048 )

/* ─────────── 统计与调试 ─────────── */
#define configUSE_TRACE_FACILITY                 1
#define configUSE_STATS_FORMATTING_FUNCTIONS     0   /* 依赖堆，全静态模式下必须关 */
#define configQUEUE_REGISTRY_SIZE                0
#define configRECORD_STACK_HIGH_ADDRESS          1
#define configUSE_LIST_DATA_INTEGRITY_CHECK_BYTES 0

/* ─────────── 可选 API（与上板保持一致，否则同一份用例会走不同分支）─────────── */
#define INCLUDE_vTaskPrioritySet                 1
#define INCLUDE_uxTaskPriorityGet                1
#define INCLUDE_vTaskDelete                      1
#define INCLUDE_vTaskSuspend                     1
#define INCLUDE_vTaskDelayUntil                  1
#define INCLUDE_vTaskDelay                       1
#define INCLUDE_xTaskGetSchedulerState           1
#define INCLUDE_xTaskGetCurrentTaskHandle        1
#define INCLUDE_uxTaskGetStackHighWaterMark      1
#define INCLUDE_xEventGroupSetBitFromISR         1
#define INCLUDE_xTimerPendFunctionCall           1
#define INCLUDE_xTimerGetTimerDaemonTaskHandle   0
#define INCLUDE_pcTaskGetTaskName                1
#define INCLUDE_eTaskGetState                    1

/* ─────────── 架构相关：全部关掉 ───────────
   这几项如果照抄 ARM 版，POSIX 端口会因为找不到 CMSIS 宏而编不过。
   configENABLE_FPU=1 在 host 上无意义；MPU/TrustZone 本来就没开。 */
#define configENABLE_FPU                         0
#define configENABLE_MPU                         0
#define configENABLE_TRUSTZONE                   0
#define configRUN_FREERTOS_SECURE_ONLY           0
#define configUSE_NEWLIB_REENTRANT               0

/* ─────────── 编译期自检 ─────────── */
#if configUSE_PORT_OPTIMISED_TASK_SELECTION == 1
#error "POSIX 端口无 CLZ 指令，configUSE_PORT_OPTIMISED_TASK_SELECTION 必须为 0"
#endif

#if configMAX_PRIORITIES < 16
#error "configMAX_PRIORITIES 必须 >= OSAL_PRIO_MAX(16)，否则 OSAL 优先级会被截断"
#endif

#if configSUPPORT_DYNAMIC_ALLOCATION == 1
#error "本配置坚持全静态分配，与上板保持同构；不要为了省事打开堆"
#endif

#endif /* FREERTOS_CONFIG_H */
