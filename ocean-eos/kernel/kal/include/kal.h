/**
 * @file kal.h
 * @brief 内核抽象层（KAL）统一入口
 * @ingroup group_osal
 */

/*
 * kal.h —— 内核抽象层（KAL）统一入口
 *
 * 这是**接口契约**，不是实现：本目录零 .c（D-V5-15）。
 * 实现分散在 kernel/rtos/<os>/kal/（每个 RTOS 一份，直调其原生 API）。
 * 为什么这样分：接口只有一处，必然不会漂移；实现分散，才不必为 N 个 RTOS
 * 造 N 层抽象。对应 OH 的 kal/ —— 差别是 OH 只有一个内核，接口与实现同目录。
 *
 * 5 个能力域（每个一个头，按"域"切，不按 OS 切）：
 *   kal_caps.h    生命周期 + 能力位
 *   kal_thread.h  线程
 *   kal_sync.h    互斥量 / 信号量 / 事件 / 临界区 / 原子
 *   kal_ipc.h     消息队列 / 固定块内存池
 *   kal_time.h    定时器 / 工作队列 / 时间 / 断言出口
 *
 * 版本：v0.2.0（V0.5：由单头 osal.h 拆为 5 个能力域头；符号名保持 osal_*）
 *
 * 兼容：osal.h 与本文件等价（旧代码不必改 include 字面量，R1）。
 *
 * 目标 port：FreeRTOS 11.3 / Zephyr 4.5 & 3.7-LTS / RT-Thread 5.3 / posix / baremetal
 */

#ifndef KAL_H
#define KAL_H

#include "kal_error.h"
#include "kal_caps.h"
#include "kal_thread.h"
#include "kal_sync.h"
#include "kal_ipc.h"
#include "kal_time.h"
#include "kal_diag.h"   /* 诊断：backtrace。与 RTOS 无关，实现见 kernel/components/backtrace */

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif /* KAL_H */
