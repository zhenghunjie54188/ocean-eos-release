/*
 * kal_port_priv.h —— ESP-IDF 端口的内部公共件（私有，不对外）
 *
 * 与 kernel/rtos/freertos/kal 的关系：ESP-IDF 内置的 FreeRTOS 是上游的修改分支，
 * API 形状基本一致但有三处硬差异，所以单开一份 esp-idf 端口而不是复用 freertos：
 *   1. 头文件路径带 freertos/ 前缀（freertos/FreeRTOS.h …）
 *   2. 调度器由 IDF 在 app_main 之前启动 —— osal_start() 不能调 vTaskStartScheduler()
 *   3. 静态分配下 idle/timer 任务内存由 IDF 自己提供 —— 不能重复定义
 *      vApplicationGetIdleTaskMemory / vApplicationGetTimerTaskMemory
 *
 * 契约（KAL）完全不变：上层 foundation/framework/components 一行不改。
 */

#ifndef KAL_PORT_PRIV_H
#define KAL_PORT_PRIV_H

#include <stddef.h>
#include <string.h>

#include "kal.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/timers.h"
#include "freertos/event_groups.h"

#define PORT_NAME_LEN    16
#define PORT_MAX_THREADS 8

/* 跨域 helper（定义在 kal_util.c，全仓唯一一份） */
void       port_name_copy(char *dst, const char *src);
TickType_t us_to_ticks(uint64_t us);
uint32_t   ipsr_read(void);      /* 1 = 当前在 ISR；走 esp_cpu_in_isr() */

#endif /* KAL_PORT_PRIV_H */
