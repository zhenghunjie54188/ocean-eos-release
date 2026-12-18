/*
 * kal_time.c —— zephyr 端口的「时间」实现（timer / workqueue / clock）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 定时器 ─────────────────────────── */

struct osal_timer {
    struct k_timer  kt;
    osal_timer_fn_t fn;
    void           *arg;
    uint64_t        period_us;
    uint8_t         auto_reload;
    char            name[NAME_LEN];
};

/* 回调运行在系统时钟中断上下文（C6：禁止阻塞） */
static void timer_expiry(struct k_timer *kt)
{
    struct osal_timer *t = (struct osal_timer *)k_timer_user_data_get(kt);
    if (t != NULL && t->fn != NULL) t->fn(t->arg);
}

int osal_timer_create_static(osal_timer_t *out, const char *name, osal_timer_fn_t fn,
                             void *arg, uint64_t period_us, uint8_t auto_reload, void *mem)
{
    if (out == NULL || mem == NULL || fn == NULL || period_us == 0u)
        return OSAL_E_INVAL;

    struct osal_timer *t = (struct osal_timer *)mem;
    memset(t, 0, sizeof(*t));
    name_copy(t->name, name);
    t->fn          = fn;
    t->arg         = arg;
    t->period_us   = period_us;
    t->auto_reload = auto_reload;

    k_timer_init(&t->kt, timer_expiry, NULL);
    k_timer_user_data_set(&t->kt, t);

    *out = t;
    return OSAL_OK;
}

int osal_timer_start(osal_timer_t t, uint64_t first_delay_us)
{
    if (t == NULL) return OSAL_E_INVAL;

    /* 首延时为 0 表示"用周期值"；若周期也为 0（创建时已拒绝）退成 1 tick */
    uint64_t delay = (first_delay_us != 0u) ? first_delay_us : t->period_us;
    k_timeout_t dur = (delay != 0u) ? us_to_timeout(delay) : K_TICKS(1);

    /* 单次定时器用 K_NO_WAIT 作 period；自动重载用周期值。
     * 不用 K_TIMEOUT_EQ 判断——它不在 v3.7.1 的公开头文件里（只在 kernel 内部头中），
     * 应用代码拿不到。 */
    k_timeout_t period = t->auto_reload ? us_to_timeout(t->period_us) : K_NO_WAIT;

    k_timer_start(&t->kt, dur, period);
    return OSAL_OK;
}

int osal_timer_stop(osal_timer_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    k_timer_stop(&t->kt);
    return OSAL_OK;
}

int osal_timer_delete(osal_timer_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    k_timer_stop(&t->kt);
    return OSAL_OK;
}

/* ─────────────────────────── 工作队列 ─────────────────────────── */

/*
 * 用「专用线程 + k_msgq」实现，与 native 端口同构。
 *
 * mem 布局：[控制块][8 对齐填充][队列项 depth*sizeof(item)][栈 stack_bytes]
 * 调用者要按这个布局给足内存；stack_bytes 由创建参数传入。
 */
struct wq_item {
    osal_wq_fn_t fn;
    void        *arg;
};

struct osal_wq {
    struct k_thread  zt;
    struct k_msgq    mq;
    struct wq_item  *items;
    uint32_t         depth;
    char             name[NAME_LEN];
};

static void wq_thread(void *p1, void *p2, void *p3)
{
    struct osal_wq *w = (struct osal_wq *)p1;
    (void)p2; (void)p3;

    for (;;) {
        struct wq_item it;
        if (k_msgq_get(&w->mq, &it, K_FOREVER) == 0) {
            if (it.fn != NULL) it.fn(it.arg);
        }
    }
}

int osal_wq_create_static(osal_wq_t *out, const char *name, uint32_t stack_bytes,
                          uint8_t prio, uint32_t depth, void *mem)
{
    if (out == NULL || mem == NULL || depth == 0u) return OSAL_E_INVAL;
    if (prio >= OSAL_PRIO_MAX || stack_bytes == 0u) return OSAL_E_INVAL;

    struct osal_wq *w = (struct osal_wq *)mem;
    memset(w, 0, sizeof(*w));
    name_copy(w->name, name);
    w->depth = depth;

    char *cur = (char *)mem + ALIGN_UP(sizeof(struct osal_wq), 8u);
    w->items  = (struct wq_item *)cur;
    cur += ALIGN_UP(depth * (uint32_t)sizeof(struct wq_item), 8u);

    k_msgq_init(&w->mq, cur, sizeof(struct wq_item), depth);
    cur += ALIGN_UP(depth * (uint32_t)sizeof(struct wq_item), 8u);

    k_tid_t tid = k_thread_create(&w->zt, (k_thread_stack_t *)cur,
                                  (size_t)stack_bytes,
                                  wq_thread, w, NULL, NULL,
                                  to_z_prio(prio), 0, K_NO_WAIT);
    if (tid == NULL) return OSAL_E_NOMEM;

#if defined(CONFIG_THREAD_NAME)
    (void)k_thread_name_set(&w->zt, w->name);
#endif

    *out = w;
    return OSAL_OK;
}

int osal_wq_submit(osal_wq_t wq, osal_wq_fn_t fn, void *arg, uint64_t timeout_us)
{
    if (wq == NULL || fn == NULL) return OSAL_E_INVAL;
    if (k_is_in_isr()) return OSAL_E_PERM;

    struct wq_item it = { .fn = fn, .arg = arg };
    int rc = k_msgq_put(&wq->mq, &it, us_to_timeout(timeout_us));
    if (rc == 0) return OSAL_OK;
    return (timeout_us == 0) ? OSAL_E_BUSY : OSAL_E_TIMEOUT;
}

int osal_wq_submit_from_isr(osal_wq_t wq, osal_wq_fn_t fn, void *arg)
{
    if (wq == NULL || fn == NULL) return OSAL_E_INVAL;

    struct wq_item it = { .fn = fn, .arg = arg };
    return (k_msgq_put(&wq->mq, &it, K_NO_WAIT) == 0) ? OSAL_OK : OSAL_E_BUSY;
}

/* ─────────────────────────── 时间 ─────────────────────────── */

uint64_t osal_time_us(void)
{
    return (uint64_t)k_uptime_get() * 1000ull;
}

uint64_t osal_time_ms(void)
{
    return (uint64_t)k_uptime_get();
}

uint64_t osal_tick_count(void)
{
    return (uint64_t)k_uptime_ticks();
}
