/**
 * @file fnd_event.h
 * @brief 事件总线（发布订阅）
 * @ingroup group_fnd_svc
 */

/*
 * fnd_event.h —— 事件总线（发布订阅）
 *
 * 三种模式（04 §4.2.2）：
 *   sync=1         发布者线程内同步调用所有订阅者 —— 订阅者必须极快
 *   sync=0         投递到事件队列，由事件线程分发（默认，解耦）
 *   _from_isr      只入队，绝不同步 —— ISR 里唯一允许的形式
 *
 * 约束：订阅者回调中不得发布同 topic（防重入风暴），不得长期阻塞。
 */

#ifndef FND_EVENT_H
#define FND_EVENT_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"
#include "fnd_topics.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 单次事件最大负载。超过请传指针（生命周期由发布方保证） */
#define FND_EVENT_MAX_DATA 64

typedef void (*fnd_event_handler_t)(fnd_topic_t topic, const void *data,
                                    size_t len, void *arg);

/** @brief 订阅；同一 (topic, handler, arg) 重复订阅返回 FND_E_STATE */
int fnd_event_subscribe(fnd_topic_t topic, fnd_event_handler_t h, void *arg);

/** @brief 退订（Ability on_stop / on_destroy 必须调，否则重复订阅会累积） */
int fnd_event_unsubscribe(fnd_topic_t topic, fnd_event_handler_t h, void *arg);

/** @brief 发布；sync != 0 时在本线程内同步分发 */
int fnd_event_publish(fnd_topic_t topic, const void *data, size_t len, uint8_t sync);

/** @brief ISR 内发布：只入队，满则返回 FND_E_BUSY（不阻塞） */
int fnd_event_publish_from_isr(fnd_topic_t topic, const void *data, size_t len);

/** @brief 启动事件分发线程（首次发布时自动调用） */
int fnd_event_init(void);

uint32_t fnd_event_subscriber_count(void);
uint32_t fnd_event_pending(void);

/** @brief 清空订阅与队列（仅单测用） */
void fnd_event_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_EVENT_H */
