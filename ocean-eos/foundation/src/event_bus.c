/*
 * event_bus.c —— 发布订阅
 *
 * 结构：静态订阅表 + 静态事件队列 + 一个分发线程。
 * 为什么要有独立分发线程：发布者（可能是定时器回调或组件线程）不该被订阅者
 * 拖住；异步投递把两者的时间解耦，这是"组件互不依赖"能成立的关键。
 */

#include <string.h>

#include "fnd_event.h"
#include "fnd_task.h"
#include "kal.h"

#define FND_EVT_SUBS   16
#define FND_EVT_DEPTH  16

typedef struct {
    fnd_topic_t         topic;
    fnd_event_handler_t h;
    void               *arg;
    uint8_t             used;
} sub_t;

typedef struct {
    fnd_topic_t topic;
    uint32_t    len;
    uint8_t     data[FND_EVENT_MAX_DATA];
} evt_item_t;

static sub_t g_subs[FND_EVT_SUBS];
static uint32_t g_sub_count;

static osal_queue_t g_q;
static uint8_t      g_q_mem[2048];


static volatile uint8_t g_inited;
static volatile uint8_t g_initing;

static void dispatch(const evt_item_t *e)
{
    /* 直接遍历共享表：订阅/退订发生在初始化或启停阶段，
       MVP 不做运行中的高频增删；若后续需要，给订阅表加引用计数。 */
    for (uint32_t i = 0; i < FND_EVT_SUBS; i++) {
        if (!g_subs[i].used) continue;
        if (g_subs[i].topic != e->topic) continue;
        g_subs[i].h(e->topic, e->data, (size_t)e->len, g_subs[i].arg);
    }
}

static void event_thread(void *arg)
{
    (void)arg;
    evt_item_t item;
    for (;;) {
        if (osal_queue_get(g_q, &item, OSAL_WAIT_FOREVER) == OSAL_OK)
            dispatch(&item);
    }
}

int fnd_event_init(void)
{
    if (g_inited) return FND_OK;

    /* D-13 / C9：建队列与建线程都不得在临界区里做（关中断 + 可能阻塞）。
     * 只用临界区保护"抢占初始化权"这一步，重活放在区外。 */
    osal_crit_key_t k = osal_crit_enter();
    if (g_inited) {
        osal_crit_exit(k);
        return FND_OK;
    }
    if (g_initing) {
        osal_crit_exit(k);
        return FND_E_STATE;      /* 另一线程正在初始化：明确失败，不并发建两份 */
    }
    g_initing = 1u;
    osal_crit_exit(k);

    if (osal_queue_create_static(&g_q, "fnd_evt", sizeof(evt_item_t),
                                 FND_EVT_DEPTH, g_q_mem) != OSAL_OK) {
        k = osal_crit_enter();
        g_initing = 0u;
        osal_crit_exit(k);
        return FND_E_STATE;
    }

    /* 走 fnd_task：这样事件线程也计入栈预算（04 §4.2.5 的硬要求）。
       自己建线程会让 [boot] 的栈总量少算一个线程，预算检查就失真了。 */
    static const fnd_task_cfg_t cfg = {
        .name = "fnd_event", .fn = event_thread, .arg = NULL,
        .stack_bytes = 4096, .prio = 3, .owner = "foundation",
    };
    if (fnd_task_spawn(&cfg) != FND_OK) {
        k = osal_crit_enter();
        g_initing = 0u;
        osal_crit_exit(k);
        return FND_E_STATE;
    }

    k = osal_crit_enter();
    g_inited = 1u;
    g_initing = 0u;
    osal_crit_exit(k);
    return FND_OK;
}

int fnd_event_subscribe(fnd_topic_t topic, fnd_event_handler_t h, void *arg)
{
    if (h == NULL || topic == FND_TOPIC_NONE) return FND_E_INVAL;
    if (fnd_event_init() != FND_OK) return FND_E_STATE;

    osal_crit_key_t k = osal_crit_enter();

    for (uint32_t i = 0; i < FND_EVT_SUBS; i++) {
        if (g_subs[i].used && g_subs[i].topic == topic &&
            g_subs[i].h == h && g_subs[i].arg == arg) {
            osal_crit_exit(k);
            return FND_E_STATE;         /* 重复订阅：泄漏的典型来源，直接拒绝 */
        }
    }
    for (uint32_t i = 0; i < FND_EVT_SUBS; i++) {
        if (!g_subs[i].used) {
            g_subs[i].used  = 1;
            g_subs[i].topic = topic;
            g_subs[i].h     = h;
            g_subs[i].arg   = arg;
            g_sub_count++;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_FULL;
}

int fnd_event_unsubscribe(fnd_topic_t topic, fnd_event_handler_t h, void *arg)
{
    if (h == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < FND_EVT_SUBS; i++) {
        if (g_subs[i].used && g_subs[i].topic == topic &&
            g_subs[i].h == h && g_subs[i].arg == arg) {
            g_subs[i].used = 0;
            if (g_sub_count > 0) g_sub_count--;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_NOOPS;
}

int fnd_event_publish(fnd_topic_t topic, const void *data, size_t len, uint8_t sync)
{
    if (topic == FND_TOPIC_NONE) return FND_E_INVAL;
    if (len > FND_EVENT_MAX_DATA) return FND_E_INVAL;   /* 大负载请传指针 */
    if (len > 0 && data == NULL) return FND_E_INVAL;

    evt_item_t e;
    e.topic = topic;
    e.len   = (uint32_t)len;
    if (len > 0) memcpy(e.data, data, len);

    if (sync) {
        dispatch(&e);
        return FND_OK;
    }

    if (fnd_event_init() != FND_OK) return FND_E_STATE;

    /* 不阻塞发布者：队列满直接返回 BUSY，由调用方决定丢弃或重试 */
    int rc = osal_queue_put(g_q, &e, 0);
    return (rc == OSAL_OK) ? FND_OK : FND_E_BUSY;
}

int fnd_event_publish_from_isr(fnd_topic_t topic, const void *data, size_t len)
{
    if (topic == FND_TOPIC_NONE) return FND_E_INVAL;
    if (len > FND_EVENT_MAX_DATA) return FND_E_INVAL;
    if (!g_inited) return FND_E_STATE;                  /* ISR 里不能建对象 */

    evt_item_t e;
    e.topic = topic;
    e.len   = (uint32_t)len;
    if (len > 0 && data != NULL) memcpy(e.data, data, len);

    int rc = osal_queue_put_from_isr(g_q, &e);
    return (rc == OSAL_OK) ? FND_OK : FND_E_BUSY;
}

uint32_t fnd_event_subscriber_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_sub_count;
    osal_crit_exit(k);
    return n;
}

uint32_t fnd_event_pending(void)
{
    return g_inited ? osal_queue_count(g_q) : 0;
}

void fnd_event_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_subs, 0, sizeof(g_subs));
    g_sub_count = 0;
    osal_crit_exit(k);
    if (g_inited) (void)osal_queue_reset(g_q);
}
