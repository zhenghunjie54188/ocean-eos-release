/**
 * @file kal_time.h
 * @brief KAL 能力域：定时器 / 工作队列 / 时间 / 断言出口
 * @ingroup group_osal
 */

/*
 * kal_time.h —— KAL 能力域：定时器 / 工作队列 / 时间 / 断言出口
 *
 * 约束：
 *   C6 定时器回调中禁止阻塞
 *   业务只用 osal_time_us()/osal_time_ms()；osal_tick_count() 仅供诊断
 */

#ifndef KAL_TIME_H
#define KAL_TIME_H

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include <stdint.h>

#include "kal_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ 定时器 ============================ */

typedef struct osal_timer *osal_timer_t;
typedef void (*osal_timer_fn_t)(void *arg);

/* 回调在 OS 的定时器上下文中执行，禁止阻塞（C6）
 * @pre  out/name/fn 非空；period_us>0；mem 足够（port 内部结构，见实现 _Static_assert）
 * @post 定时器已创建但未启动；句柄写入 *out
 * @isr  禁止 */
int osal_timer_create_static(osal_timer_t *out, const char *name, osal_timer_fn_t fn,
                             void *arg, uint64_t period_us, uint8_t auto_reload, void *mem);
/* @pre  t 有效；first_delay_us=0 表示立刻按 period 起算
 * @post 定时器启动（first_delay_us 覆盖首次触发间隔）
 * @isr  禁止 */
int osal_timer_start(osal_timer_t t, uint64_t first_delay_us);
/* @pre  t 有效；@post 停止（已在回调中调用则等待回调返回后才保证停止）
 * @isr  禁止 */
int osal_timer_stop(osal_timer_t t);
/* @pre  定时器已停止且回调不在运行
 * @post 句柄注销（静态内存由调用者持有）
 * @isr  禁止 */
int osal_timer_delete(osal_timer_t t);

/* ============================ 工作队列 ============================ */

typedef struct osal_wq *osal_wq_t;
typedef void (*osal_wq_fn_t)(void *arg);

/* @pre  out/name 非空；stack_bytes 足够跑 fn（建议 ≥2KB）；depth>0；mem 足够
 * @post 工作队列线程已创建（由 port 决定是否立即调度）
 * @isr  禁止 */
int osal_wq_create_static(osal_wq_t *out, const char *name, uint32_t stack_bytes,
                          uint8_t prio, uint32_t depth, void *mem);
/* @pre  wq/fn 非空；非 ISR
 * @post 投递一个工作项；满且 timeout=0 → OSAL_E_BUSY
 * @isr  禁止 */
int osal_wq_submit(osal_wq_t wq, osal_wq_fn_t fn, void *arg, uint64_t timeout_us);
/* @pre  wq/fn 非空；@post 投递或返回 OSAL_E_BUSY（不阻塞）
 * @isr  允许 */
int osal_wq_submit_from_isr(osal_wq_t wq, osal_wq_fn_t fn, void *arg);

/* ============================ 时间 ============================ */

/* @pre  无
 * @post 单调递增微秒（不保证从 0 起算，跨 wrap 靠差值使用）
 * @isr  允许（只读） */
uint64_t osal_time_us(void);        /* 单调微秒，业务统一用它 */
/* @pre  无
 * @post 单调递增毫秒（= time_us/1000，非独立计数）
 * @isr  允许 */
uint64_t osal_time_ms(void);
/* @pre  无
 * @post 内核 tick 计数；仅供诊断，业务禁止使用（tick 频率随 port 变）
 * @isr  允许 */
uint64_t osal_tick_count(void);     /* 仅诊断，业务禁止使用 */

/* ============================ 断言 ============================ */

/*
 * 默认实现（kernel/support/security/panic.c）：打印位置与表达式后 abort()。
 * 需要关中断 / 存现场 / 写看门狗时，用同名 strong 符号覆盖（默认实现是 weak）。
 *
 * @pre  file/expr 非空（来自 OSAL_ASSERT 宏）；msg 可为 NULL
 * @post **不返回**；默认实现打印后 abort()，强符号覆盖者须自行确保最终复位/停机
 * @isr  允许（故障常在 ISR 中触发，实现不得分配内存、不得阻塞）
 */
void osal_panic(const char *file, int line, const char *expr, const char *msg);

#define OSAL_ASSERT(c)  do { if (!(c)) osal_panic(__FILE__, __LINE__, #c, NULL); } while (0)
#define OSAL_ASSERT_MSG(c, m) do { if (!(c)) osal_panic(__FILE__, __LINE__, #c, (m)); } while (0)

#ifdef __cplusplus
}
#endif

#endif /* KAL_TIME_H */
