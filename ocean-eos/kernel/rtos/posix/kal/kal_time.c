/*
 * kal_time.c —— posix 端口的「时间」实现（timer / workqueue / clock）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 定时器 ─────────────────────────── */

struct osal_timer {
    pthread_t        tid;
    pthread_mutex_t  m;
    pthread_cond_t   c;
    osal_timer_fn_t  fn;
    void            *arg;
    uint64_t         period_us;
    uint8_t          auto_reload;
    int              active;
    int              stop_req;
    char             name[NAME_LEN];
};

static void *timer_thread(void *p)
{
    struct osal_timer *t = (struct osal_timer *)p;

    for (;;) {
        pthread_mutex_lock(&t->m);
        if (t->stop_req) { pthread_mutex_unlock(&t->m); break; }

        struct timespec ts;
        abs_mono(t->period_us, &ts);
        int rc = pthread_cond_timedwait(&t->c, &t->m, &ts);
        int stopped = t->stop_req;
        pthread_mutex_unlock(&t->m);

        if (stopped) break;
        if (rc == ETIMEDOUT) {
            t->fn(t->arg);                  /* C6：回调内禁止阻塞 */
            if (!t->auto_reload) {
                pthread_mutex_lock(&t->m);
                t->active = 0;
                pthread_mutex_unlock(&t->m);
                break;
            }
        }
    }
    return NULL;
}

int osal_timer_create_static(osal_timer_t *out, const char *name, osal_timer_fn_t fn,
                             void *arg, uint64_t period_us, uint8_t auto_reload, void *mem)
{
    if (out == NULL || mem == NULL || fn == NULL || period_us == 0) return OSAL_E_INVAL;

    struct osal_timer *t = (struct osal_timer *)mem;
    memset(t, 0, sizeof(*t));
    PORT_NAME_COPY(t->name, name);
    t->fn          = fn;
    t->arg         = arg;
    t->period_us   = period_us;
    t->auto_reload = auto_reload;

    if (pthread_mutex_init(&t->m, NULL) != 0) return OSAL_E_STATE;
    if (cond_init_mono(&t->c) != OSAL_OK) { pthread_mutex_destroy(&t->m); return OSAL_E_STATE; }

    *out = t;
    return OSAL_OK;
}

int osal_timer_start(osal_timer_t t, uint64_t first_delay_us)
{
    if (t == NULL) return OSAL_E_INVAL;
    if (t->active) return OSAL_E_BUSY;

    if (first_delay_us != 0) {
        uint64_t saved = t->period_us;
        t->period_us = first_delay_us;
        int rc = pthread_create(&t->tid, NULL, timer_thread, t);
        t->period_us = saved;
        if (rc != 0) return map_pthread(rc, 0);
    } else {
        int rc = pthread_create(&t->tid, NULL, timer_thread, t);
        if (rc != 0) return map_pthread(rc, 0);
    }

    t->stop_req = 0;
    t->active   = 1;
    return OSAL_OK;
}

int osal_timer_stop(osal_timer_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    if (!t->active) return OSAL_E_STATE;

    pthread_mutex_lock(&t->m);
    t->stop_req = 1;
    pthread_cond_signal(&t->c);
    pthread_mutex_unlock(&t->m);

    pthread_join(t->tid, NULL);
    t->active   = 0;
    t->stop_req = 0;
    return OSAL_OK;
}

int osal_timer_delete(osal_timer_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    if (t->active) osal_timer_stop(t);
    pthread_mutex_destroy(&t->m);
    pthread_cond_destroy(&t->c);
    return OSAL_OK;
}

/* ─────────────────────────── 工作队列 ─────────────────────────── */

struct wq_item {
    osal_wq_fn_t fn;
    void        *arg;
};

struct osal_wq {
    pthread_t       tid;
    pthread_mutex_t m;
    pthread_cond_t  c;
    struct wq_item *items;
    uint32_t        depth;
    uint32_t        head;
    uint32_t        count;
    int             stop_req;
    char            name[NAME_LEN];
};

static void *wq_thread(void *p)
{
    struct osal_wq *w = (struct osal_wq *)p;

    for (;;) {
        pthread_mutex_lock(&w->m);
        while (w->count == 0 && !w->stop_req) pthread_cond_wait(&w->c, &w->m);
        if (w->count == 0 && w->stop_req) { pthread_mutex_unlock(&w->m); break; }

        struct wq_item it = w->items[w->head];
        w->head = (w->head + 1u) % w->depth;
        w->count--;
        pthread_mutex_unlock(&w->m);

        it.fn(it.arg);
    }
    return NULL;
}

int osal_wq_create_static(osal_wq_t *out, const char *name, uint32_t stack_bytes,
                          uint8_t prio, uint32_t depth, void *mem)
{
    (void)stack_bytes; (void)prio;      /* native：交给 pthread 默认值 */

    if (out == NULL || mem == NULL || depth == 0) return OSAL_E_INVAL;

    /* mem 布局：[控制块][队列项] */
    struct osal_wq *w = (struct osal_wq *)mem;
    memset(w, 0, sizeof(*w));
    PORT_NAME_COPY(w->name, name);
    w->depth = depth;
    w->items = (struct wq_item *)((uint8_t *)mem + ((sizeof(struct osal_wq) + 15u) & ~15u));

    if (pthread_mutex_init(&w->m, NULL) != 0) return OSAL_E_STATE;
    if (cond_init_mono(&w->c) != OSAL_OK) { pthread_mutex_destroy(&w->m); return OSAL_E_STATE; }

    if (pthread_create(&w->tid, NULL, wq_thread, w) != 0) {
        pthread_cond_destroy(&w->c); pthread_mutex_destroy(&w->m);
        return OSAL_E_STATE;
    }

    *out = w;
    return OSAL_OK;
}

static int wq_submit_common(osal_wq_t w, osal_wq_fn_t fn, void *arg, uint64_t timeout_us)
{
    if (w == NULL || fn == NULL) return OSAL_E_INVAL;

    pthread_mutex_lock(&w->m);
    struct timespec ts;
    if (timeout_us != OSAL_WAIT_FOREVER) abs_mono(timeout_us, &ts);

    while (w->count == w->depth) {
        if (timeout_us == 0) { pthread_mutex_unlock(&w->m); return OSAL_E_BUSY; }
        if (timeout_us == OSAL_WAIT_FOREVER) {
            pthread_cond_wait(&w->c, &w->m);
        } else if (pthread_cond_timedwait(&w->c, &w->m, &ts) == ETIMEDOUT) {
            pthread_mutex_unlock(&w->m);
            return OSAL_E_TIMEOUT;
        }
    }

    uint32_t idx = (w->head + w->count) % w->depth;
    w->items[idx].fn  = fn;
    w->items[idx].arg = arg;
    w->count++;
    pthread_cond_signal(&w->c);
    pthread_mutex_unlock(&w->m);
    return OSAL_OK;
}

int osal_wq_submit(osal_wq_t wq, osal_wq_fn_t fn, void *arg, uint64_t timeout_us)
{
    return wq_submit_common(wq, fn, arg, timeout_us);
}

int osal_wq_submit_from_isr(osal_wq_t wq, osal_wq_fn_t fn, void *arg)
{
    return wq_submit_common(wq, fn, arg, 0);
}

/* ─────────────────────────── 时间 ─────────────────────────── */

uint64_t osal_time_us(void)
{
    return now_us_mono();
}

uint64_t osal_time_ms(void)
{
    return now_us_mono() / 1000ull;
}

uint64_t osal_tick_count(void)
{
    return now_us_mono() / 1000ull;   /* 以 1 ms 为 tick 基准，仅诊断用 */
}
