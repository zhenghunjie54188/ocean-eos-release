/*
 * kal_time.c —— ESP-IDF 端口的「时间」实现（timer / workqueue / clock）
 *
 * 与 ARM freertos 端口的差异：不需要"调度器前用 DWT 计时"的补丁 ——
 * ESP-IDF 在 app_main 之前就已经起了调度器，osal_time_us 一进来 tick 就在走，
 * [boot] t_ms 直接是真实毫秒差。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 定时器 ─────────────────────────── */

struct osal_timer {
    StaticTimer_t   sb;
    TimerHandle_t   h;
    osal_timer_fn_t fn;
    void           *arg;
    uint8_t         auto_reload;
    uint32_t        period_us;
    char            name[PORT_NAME_LEN];
};

/* 调用方 foundation/src/timer.c 每槽 256 字节 */
#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_timer) <= 256u,
               "struct osal_timer > 256 B (fnd_timer g_timer_mem slot)");
#endif

static void timer_trampoline(TimerHandle_t h)
{
    /* 回调在定时器服务任务上下文：禁止阻塞（C6） */
    struct osal_timer *t = (struct osal_timer *)pvTimerGetTimerID(h);
    if (t != NULL && t->fn != NULL) t->fn(t->arg);
}

int osal_timer_create_static(osal_timer_t *out, const char *name, osal_timer_fn_t fn,
                             void *arg, uint64_t period_us, uint8_t auto_reload, void *mem)
{
    if (out == NULL || mem == NULL || fn == NULL || period_us == 0) return OSAL_E_INVAL;

    struct osal_timer *t = (struct osal_timer *)mem;
    memset(t, 0, sizeof(*t));
    port_name_copy(t->name, name);
    t->fn          = fn;
    t->arg         = arg;
    t->auto_reload = auto_reload;
    t->period_us   = (uint32_t)period_us;

    TickType_t period_ticks = us_to_ticks(period_us);
    t->h = xTimerCreateStatic(t->name, period_ticks,
                              (auto_reload != 0) ? pdTRUE : pdFALSE,
                              t, timer_trampoline, &t->sb);
    if (t->h == NULL) return OSAL_E_NOMEM;

    *out = t;
    return OSAL_OK;
}

int osal_timer_start(osal_timer_t t, uint64_t first_delay_us)
{
    if (t == NULL) return OSAL_E_INVAL;

    if (first_delay_us != 0) {
        if (xTimerChangePeriod(t->h, us_to_ticks(first_delay_us), 0) != pdPASS)
            return OSAL_E_BUSY;
    }
    return (xTimerStart(t->h, 0) == pdPASS) ? OSAL_OK : OSAL_E_BUSY;
}

int osal_timer_stop(osal_timer_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    return (xTimerStop(t->h, 0) == pdPASS) ? OSAL_OK : OSAL_E_STATE;
}

int osal_timer_delete(osal_timer_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    if (t->h != NULL) (void)xTimerDelete(t->h, 0);
    t->h = NULL;
    return OSAL_OK;
}

/* ─────────────────────────── 工作队列 ─────────────────────────── */

struct wq_item {
    osal_wq_fn_t fn;
    void        *arg;
};

struct osal_wq {
    StaticTask_t      tcb;
    StackType_t      *stack;
    TaskHandle_t      task;
    StaticQueue_t     qsb;
    QueueHandle_t     q;
    struct wq_item   *items;
    uint32_t          depth;
    char              name[PORT_NAME_LEN];
};

static void wq_trampoline(void *p)
{
    struct osal_wq *w = (struct osal_wq *)p;
    struct wq_item it;
    for (;;) {
        if (xQueueReceive(w->q, &it, portMAX_DELAY) == pdTRUE) {
            if (it.fn != NULL) it.fn(it.arg);
        }
    }
}

int osal_wq_create_static(osal_wq_t *out, const char *name, uint32_t stack_bytes,
                          uint8_t prio, uint32_t depth, void *mem)
{
    if (out == NULL || mem == NULL || depth == 0) return OSAL_E_INVAL;
    if (prio >= configMAX_PRIORITIES) return OSAL_E_INVAL;

    /* mem 布局：[控制块][队列存储][队列项数组][栈] —— 由调用者按需给足 */
    struct osal_wq *w = (struct osal_wq *)mem;
    memset(w, 0, sizeof(*w));
    port_name_copy(w->name, name);
    w->depth = depth;

    uint32_t words = stack_bytes / (uint32_t)sizeof(StackType_t);
    if (words < (uint32_t)configMINIMAL_STACK_SIZE) words = configMINIMAL_STACK_SIZE;

    uint8_t *cursor = (uint8_t *)mem + ((sizeof(struct osal_wq) + 15u) & ~15u);
    uint8_t *qstore = cursor;
    cursor += ((size_t)depth * sizeof(struct wq_item) + 15u) & ~15u;
    w->items = (struct wq_item *)cursor;
    cursor += ((size_t)depth * sizeof(struct wq_item) + 15u) & ~15u;
    w->stack = (StackType_t *)cursor;

    w->q = xQueueCreateStatic(depth, sizeof(struct wq_item), qstore, &w->qsb);
    if (w->q == NULL) return OSAL_E_NOMEM;

    w->task = xTaskCreateStatic(wq_trampoline, w->name, words, w, prio,
                                w->stack, &w->tcb);
    if (w->task == NULL) return OSAL_E_NOMEM;

    *out = w;
    return OSAL_OK;
}

int osal_wq_submit(osal_wq_t wq, osal_wq_fn_t fn, void *arg, uint64_t timeout_us)
{
    if (wq == NULL || fn == NULL) return OSAL_E_INVAL;

    struct wq_item it = { .fn = fn, .arg = arg };
    if (xQueueSend(wq->q, &it, us_to_ticks(timeout_us)) != pdTRUE)
        return (timeout_us == 0) ? OSAL_E_BUSY : OSAL_E_TIMEOUT;
    return OSAL_OK;
}

int osal_wq_submit_from_isr(osal_wq_t wq, osal_wq_fn_t fn, void *arg)
{
    if (wq == NULL || fn == NULL) return OSAL_E_INVAL;

    struct wq_item it = { .fn = fn, .arg = arg };
    BaseType_t woken = pdFALSE;
    BaseType_t ok = xQueueSendFromISR(wq->q, &it, &woken);
    portYIELD_FROM_ISR(woken);
    return (ok == pdTRUE) ? OSAL_OK : OSAL_E_BUSY;
}

/* ─────────────────────────── 时钟 ─────────────────────────── */

uint64_t osal_time_us(void)
{
    return (uint64_t)xTaskGetTickCount() * (1000000ull / (uint64_t)configTICK_RATE_HZ);
}

uint64_t osal_time_ms(void)
{
    return (uint64_t)xTaskGetTickCount() * (1000ull / (uint64_t)configTICK_RATE_HZ);
}

uint64_t osal_tick_count(void)
{
    return (uint64_t)xTaskGetTickCount();
}
