/**
 * @file app.h
 * @brief App / Context（re-export fnd_app + ctx 扩展）
 * @ingroup group_framework
 */

/*
 * app.h —— App / Context（re-export fnd_app + ctx 扩展）
 *
 * ctx 扩展是本层新增：带归属的事件订阅（destroy 时由框架自动退订）、
 * 配置读、能力位查询。实现见 framework/src/ctx_ext.c。
 */

#ifndef FRAMEWORK_APP_H
#define FRAMEWORK_APP_H

#include <stddef.h>
#include <stdint.h>

#include "fnd_app.h"
#include "fnd_event.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 订阅事件并记录归属（归属某个 App 的 ctx）。
 * @pre  ctx/h 非 NULL；topic 非 FND_TOPIC_NONE；同一 App 订阅不超过 8 条
 * @post 成功返回 FND_OK；同一 App 超过 8 条或全局池满返回 FND_E_NOMEM；
 *       重复订阅返回 FND_E_STATE；App destroy 时自动退订
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_ctx_subscribe(fnd_app_ctx_t *ctx, fnd_topic_t topic,
                          fnd_event_handler_t h, void *arg);

/** 退订指定订阅（执行器仍会随 App destroy 自动退订剩余订阅）。
 * @pre  ctx/h 非 NULL
 * @post 找到归属记录并退订返回 FND_OK；未找到返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_ctx_unsubscribe(fnd_app_ctx_t *ctx, fnd_topic_t topic,
                            fnd_event_handler_t h, void *arg);

/** 以 App 名义发布事件（异步广播）。
 * @pre  ctx 非 NULL；topic 非 FND_TOPIC_NONE；len <= FND_EVENT_MAX_DATA；
 *       len > 0 时 data 非 NULL
 * @post 已入事件队列返回 FND_OK；队列满返回 FND_E_BUSY
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_ctx_publish(fnd_app_ctx_t *ctx, fnd_topic_t topic,
                        const void *data, size_t len);

/** 读配置字符串（当前值；未设置时返回空串/已登记的默认值）。
 * @pre  ctx/key/out 非 NULL；cap > 0
 * @post 成功写入以 0 结尾的配置值并返回 FND_OK；表满返回 FND_E_NOMEM
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_ctx_config_str(fnd_app_ctx_t *ctx, const char *key,
                           char *out, size_t cap);

/** 取平台能力位（与 fnd_cap_mask 同值）。
 * @pre  ctx 非 NULL（为 NULL 返回 0）
 * @post 返回能力位掩码
 * @isr  允许（只读）
 * 上下文：任意 */
uint32_t fnd_app_ctx_caps(fnd_app_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_APP_H */
