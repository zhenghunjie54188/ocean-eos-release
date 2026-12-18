/*
 * kal_time.c —— freertos 端口的「时间」实现（timer / workqueue / clock）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"
#if defined(__arm__) || defined(__thumb__)
#include "arch_cpup.h"
#endif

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

    /* 定时器命令走内核命令队列，超时给 0 = 不等待 */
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

/* G-4 / C6：调度器启动前 tick 恒为 0，启动耗时（[boot] t_ms）测不出来。
 * 主内核（Cortex-M4）用 DWT->CYCCNT 计数；首次调用时使能并把基准归零，
 * 所以 osal_time_us 在调度器前返回"自首次取时起"的微秒数 —— 调用方在
 * main 入口先取一次（fnd_boot_time_mark），summary 再取一次即可得耗时。
 * 调度器起来后仍走 tick（与 RTOS 时间一致，DWT 会 25.5 s 回绕不适合长跑）。 */
#if defined(__arm__) || defined(__thumb__)
static uint8_t  g_pre_sched_init;
static uint32_t g_pre_sched_base;

static uint64_t pre_sched_us(void)
{
    if (!g_pre_sched_init) {
        arch_cycle_enable();
        g_pre_sched_base = arch_cycle_count();
        g_pre_sched_init = 1u;
        return 0ull;
    }
    uint32_t delta = arch_cycle_count() - g_pre_sched_base;
    return ((uint64_t)delta * 1000000ull) / (uint64_t)configCPU_CLOCK_HZ;
}

static int pre_sched(void)
{
    return (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) ? 1 : 0;
}
#endif

uint64_t osal_time_us(void)
{
#if defined(__arm__) || defined(__thumb__)
    if (pre_sched()) return pre_sched_us();
#endif
    return (uint64_t)xTaskGetTickCount() * (1000000ull / (uint64_t)configTICK_RATE_HZ);
}

uint64_t osal_time_ms(void)
{
#if defined(__arm__) || defined(__thumb__)
    if (pre_sched()) return pre_sched_us() / 1000ull;
#endif
    return (uint64_t)xTaskGetTickCount() * (1000ull / (uint64_t)configTICK_RATE_HZ);
}

uint64_t osal_tick_count(void)
{
    return (uint64_t)xTaskGetTickCount();
}
