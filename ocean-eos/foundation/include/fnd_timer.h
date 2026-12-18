/**
 * @file fnd_timer.h
 * @brief 定时器（Foundation 对 OSAL 的薄封装）
 * @ingroup group_fnd_svc
 */

/*
 * fnd_timer.h —— 定时器（Foundation 对 OSAL 的薄封装）
 *
 * 为什么需要这一层：
 *   06 §6.4 要求"周期执行用 osal_timer"，但同文档 R3 禁止 apps/ include osal/。
 *   两条规定直接冲突。解法是 Foundation 提供 fnd_timer，应用只碰 fnd_*，
 *   这样"应用层零 #ifdef、零 osal 依赖"这条才能真正成立。
 *
 * 回调在 OS 的定时器上下文中执行：**禁止阻塞**（C6）。
 * 需要做事就 fnd_event_publish 投递出去，交给事件线程。
 */

#ifndef FND_TIMER_H
#define FND_TIMER_H

#include <stdint.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fnd_timer *fnd_timer_t;
typedef void (*fnd_timer_fn)(void *arg);

/**
 * @brief      创建定时器（静态分配）
 * @param[out] out     定时器句柄
 * @param[in]  name    名称，用于调试
 * @param[in]  fn      回调，**不得阻塞**
 * @param[in]  arg     回调参数
 * @param[in]  period_us 周期（微秒）
 * @param[in]  auto_reload 1 = 周期触发，0 = 单次
 * @return     0 成功；负值为 FND_E_*
 * @note       任务上下文调用；回调在定时器上下文，禁止 osal_mutex_lock 等阻塞调用
 */
int fnd_timer_create(fnd_timer_t *out, const char *name, fnd_timer_fn fn,
                     void *arg, uint64_t period_us, uint8_t auto_reload);

/** @brief 启动；first_delay_us = 0 表示立即按周期开始 */
int fnd_timer_start(fnd_timer_t t, uint64_t first_delay_us);

/** @brief 停止（可再次 start） */
int fnd_timer_stop(fnd_timer_t t);

/** @brief 销毁并归还槽位（A3：Ability 反复启停必须用它，否则槽位耗尽） */
int fnd_timer_destroy(fnd_timer_t t);

#ifdef __cplusplus
}
#endif

#endif /* FND_TIMER_H */
