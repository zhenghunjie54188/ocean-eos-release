/**
 * @file want.h
 * @brief 意图（同步点名 / 异步队列）
 * @ingroup group_framework
 */

/*
 * want.h —— 意图（同步点名 / 异步队列）
 *
 * 与 fnd_event 的分工不变：
 *   want  = 同步点名（一对一、有返回值）
 *   event = 异步广播（一对多、无返回值）
 *
 * 约束（13 §13.5 ③ / §9.3 E-3/E-4）：
 *   W1 一个 action 只能有一个 handler（多播归 event）
 *   W2 want_send 在调用方任务栈上同步执行，handler 不得阻塞 >10 ms
 *   W3 want_post 队列满返回 FND_E_NOMEM（不阻塞），不把调用方拖死
 *   W4 handler 内再 want_send 限深度 2，超深返回 FND_E_STATE
 *   W5 target 目前为保留字段：路由只按 action 匹配（无注册者名可查）
 */

#ifndef FRAMEWORK_WANT_H
#define FRAMEWORK_WANT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef FRAMEWORK_WANT_MAX
#define FRAMEWORK_WANT_MAX   8u    /* 路由表容量（编译期可配） */
#endif
#ifndef FRAMEWORK_WANT_Q
#define FRAMEWORK_WANT_Q     4u    /* 异步队列深度（0 = 不编 want_post） */
#endif

#define FRAMEWORK_WANT_PARAM_MAX  64u   /* 参数拷贝上限（E-3） */
#define FRAMEWORK_WANT_ACTION_MAX 24u   /* action 名字上限（含结尾 0） */

typedef struct {
    const char *action;     /* 必填：命名空间.动作，如 "sensor.sample.start" */
    const char *target;     /* 可选：保留字段（当前不参与路由） */
    const void *param;      /* 可选；param_len == 0 时可为 NULL */
    uint16_t    param_len;  /* 参数长度，上限 FRAMEWORK_WANT_PARAM_MAX */
    uint8_t     flags;      /* 保留，置 0 */
} want_t;

typedef int (*want_handler_t)(const want_t *w, void *ctx);

/** 注册一个 action 的处理者（action 保存指针，须为静态生命周期字符串）。
 * @pre  action/fn 非 NULL；action 长度 < FRAMEWORK_WANT_ACTION_MAX
 * @post 成功写入路由表；重复注册返回 FND_E_STATE；表满返回 FND_E_FULL
 * @isr  禁止
 * 上下文：任务上下文；内部临界区极短，不可在 ISR 调用 */
int want_register(const char *action, want_handler_t fn, void *ctx);

/** 注销路由（action 与 fn 必须同时匹配）。
 * @pre  action/fn 非 NULL
 * @post 匹配项被移除并返回 FND_OK；未找到返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int want_unregister(const char *action, want_handler_t fn);

/** 同步派发：调用 handler 并返回它的返回值。
 * @pre  w/w->action 非 NULL；param_len <= FRAMEWORK_WANT_PARAM_MAX；
 *       param_len > 0 时 w->param 非 NULL
 * @post 命中路由则返回 handler 的返回值；无路由返回 FND_E_NODEV；
 *       参数非法返回 FND_E_INVAL；嵌套超过 2 层返回 FND_E_STATE
 * @isr  禁止（在调用方任务栈上执行 handler）
 * 上下文：任务上下文；返回语义 = handler 返回值，调用方需判负值 */
int want_send(const want_t *w);

/** 异步派发：参数与 action 拷入队列后立即返回，由框架工作线程调 handler。
 * @pre  w/w->action 非 NULL；param_len <= FRAMEWORK_WANT_PARAM_MAX；
 *       param_len > 0 时 w->param 非 NULL；首次调用须在任务上下文完成初始化
 * @post 入队成功返回 FND_OK；无路由返回 FND_E_NODEV；
 *       参数超限返回 FND_E_INVAL；队列满返回 FND_E_NOMEM（不阻塞）
 * @isr  允许（队列已初始化后走 ISR 安全带；未初始化时返回 FND_E_STATE）
 * 上下文：任务或 ISR（handler 在框架工作线程执行） */
int want_post(const want_t *w);

/** 路由表条数（诊断）。
 * @pre  无
 * @post 返回当前已注册路由数
 * @isr  允许（只读计数）
 * 上下文：任意 */
uint32_t want_count(void);

/** 异步队列待处理深度（诊断）。
 * @pre  无
 * @post 返回队列中尚未执行的工作项数（未初始化返回 0）
 * @isr  允许（只读计数）
 * 上下文：任意 */
uint32_t want_pending(void);

/** 清除全部路由并清空队列（仅单测用）。
 * @pre  无（建议在无并发派发时调用）
 * @post 路由表为空、队列清空
 * @isr  禁止
 * 上下文：任务上下文（单测） */
void want_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_WANT_H */
