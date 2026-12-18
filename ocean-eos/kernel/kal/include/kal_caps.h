/**
 * @file kal_caps.h
 * @brief KAL 能力域：生命周期与能力位
 * @ingroup group_osal
 */

/*
 * kal_caps.h —— KAL 能力域：生命周期与能力位
 *
 * KAL（Kernel Abstraction Layer）的契约分 5 个头，本文件是其中之一：
 *   kal_caps.h   生命周期 + 能力位（本文件）
 *   kal_thread.h 线程
 *   kal_sync.h   互斥量 / 信号量 / 事件 / 临界区 / 原子
 *   kal_ipc.h    消息队列 / 固定块内存池
 *   kal_time.h   定时器 / 工作队列 / 时间
 *
 * 归属（D-V5-15）：接口只有这一份，零实现；实现分散在各 rtos/<os>/kal/。
 * 换一个 RTOS = 在 rtos/<os>/ 下补一份实现，接口不动。
 */

#ifndef KAL_CAPS_H
#define KAL_CAPS_H

#include <stdint.h>

#include "kal_error.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef OSAL_PRIO_MAX
#define OSAL_PRIO_MAX        16u      /* C1：优先级 0 = 最低，范围 [0, OSAL_PRIO_MAX) */
#endif

/* 能力位：port 声明"这台目标实际支持什么"，上层据此分支，而不是按 OS 名 #ifdef。
 * 未声明的位一律视为不支持 —— 推断"应该支持"是跨 OS 移植最常见的 bug 来源。 */
#define OSAL_CAP_PREEMPT    (1u << 0)
#define OSAL_CAP_PRIO       (1u << 1)
#define OSAL_CAP_BLOCKING   (1u << 2)
#define OSAL_CAP_ISR_API    (1u << 3)
#define OSAL_CAP_TIMER      (1u << 4)
#define OSAL_CAP_STAT       (1u << 5)

/* @pre  启动最早；@post 返回 OSAL_OK（本层目前无独立初始化，端口自备）
 * @isr  禁止（调度器未起） */
int      osal_init(void);
/* FreeRTOS/RT-Thread: 不返回；Zephyr: 立即返回；baremetal: 主循环。
 * @pre  osal_init 已成功且 app_start 已创建任务
 * @post 进入调度器，之后才允许阻塞调用
 * @isr  禁止 */
void     osal_start(void);
/* @pre  无（可在 osal_init 之前调用）
 * @post 返回 KAL 接口版本（取自 driver/hdi/include/version.h 的单一来源）
 * @isr  允许 */
uint32_t osal_version(void);
/* 能力位：port 声明"这台目标实际支持什么"，上层据此分支，而不是按 OS 名 #ifdef
 * @pre  无
 * @post 返回 OSAL_CAP_* 位掩码，未声明的位视为不支持
 * @isr  允许 */
uint32_t osal_caps(void);

/* 应用侧统一入口，由 port 在 osal_init 之后调用
 * @pre  内核对象表已可用；@post 应用对象创建完毕
 * @isr  禁止（不得阻塞） */
void     app_init(void);        /* 创建对象，不得阻塞 */
/* @pre  app_init 已返回；@post 应用任务已创建，返回后由 port 调 osal_start
 * @isr  禁止 */
void     app_start(void);       /* 创建任务，返回后由 port 调 osal_start */

#ifdef __cplusplus
}
#endif

#endif /* KAL_CAPS_H */
