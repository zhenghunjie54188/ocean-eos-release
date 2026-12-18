/*
 * kal_sync.c —— freertos 端口的「同步与临界区」实现（mutex / semaphore / event / critical / atomic）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 互斥量 ─────────────────────────── */

struct osal_mutex {
    StaticSemaphore_t sb;
    SemaphoreHandle_t h;
    char              name[PORT_NAME_LEN];
};


/* 契约自检：调用方按 OSAL_MUTEX_MEM_BYTES 提供缓冲，本实现必须装得下。
   只在 32 位指针（arm-none-eabi / gcc -m32）下检查 —— 64 位主机的 sizeof 不可比。 */
#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_mutex) <= OSAL_MUTEX_MEM_BYTES,
               "OSAL_MUTEX_MEM_BYTES too small for struct osal_mutex");
#endif

int osal_mutex_create_static(osal_mutex_t *out, const char *name, void *mem)
{
    if (out == NULL || mem == NULL) return OSAL_E_INVAL;

    struct osal_mutex *m = (struct osal_mutex *)mem;
    memset(m, 0, sizeof(*m));
    port_name_copy(m->name, name);

    m->h = xSemaphoreCreateMutexStatic(&m->sb);
    if (m->h == NULL) return OSAL_E_NOMEM;

    *out = m;
    return OSAL_OK;
}

int osal_mutex_lock(osal_mutex_t m, uint64_t timeout_us)
{
    if (m == NULL) return OSAL_E_INVAL;
    if (osal_in_isr()) return OSAL_E_STATE;      /* 互斥量不得在 ISR 用 */

    TickType_t ticks = us_to_ticks(timeout_us);
    if (xSemaphoreTake(m->h, ticks) != pdTRUE)
        return (timeout_us == OSAL_WAIT_FOREVER) ? OSAL_E_STATE : OSAL_E_TIMEOUT;
    return OSAL_OK;
}

int osal_mutex_unlock(osal_mutex_t m)
{
    if (m == NULL) return OSAL_E_INVAL;
    return (xSemaphoreGive(m->h) == pdTRUE) ? OSAL_OK : OSAL_E_STATE;
}

int osal_mutex_delete(osal_mutex_t m)
{
    if (m == NULL) return OSAL_E_INVAL;
    vSemaphoreDelete(m->h);           /* 静态内存由调用者持有，这里只注销句柄 */
    m->h = NULL;
    return OSAL_OK;
}

/* ─────────────────────────── 信号量 ─────────────────────────── */

struct osal_sem {
    StaticSemaphore_t sb;
    SemaphoreHandle_t h;
    char              name[PORT_NAME_LEN];
};

#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_sem) <= OSAL_SEM_MEM_BYTES, "OSAL_SEM_MEM_BYTES too small for struct osal_sem");
#endif

int osal_sem_create_static(osal_sem_t *out, const char *name,
                           uint32_t initial, uint32_t max, void *mem)
{
    if (out == NULL || mem == NULL) return OSAL_E_INVAL;
    if (max != 0 && initial > max) return OSAL_E_INVAL;

    struct osal_sem *s = (struct osal_sem *)mem;
    memset(s, 0, sizeof(*s));
    port_name_copy(s->name, name);

    if (max <= 1) {
        s->h = xSemaphoreCreateBinaryStatic(&s->sb);
        if (s->h != NULL && initial == 1) (void)xSemaphoreGive(s->h);
    } else {
        s->h = xSemaphoreCreateCountingStatic(max, initial, &s->sb);
    }
    if (s->h == NULL) return OSAL_E_NOMEM;

    *out = s;
    return OSAL_OK;
}

int osal_sem_wait(osal_sem_t s, uint64_t timeout_us)
{
    if (s == NULL) return OSAL_E_INVAL;
    if (osal_in_isr()) return OSAL_E_PERM;

    if (xSemaphoreTake(s->h, us_to_ticks(timeout_us)) != pdTRUE)
        return (timeout_us == OSAL_WAIT_FOREVER) ? OSAL_E_STATE : OSAL_E_TIMEOUT;
    return OSAL_OK;
}

int osal_sem_post(osal_sem_t s)
{
    if (s == NULL) return OSAL_E_INVAL;
    return (xSemaphoreGive(s->h) == pdTRUE) ? OSAL_OK : OSAL_E_BUSY;
}

int osal_sem_post_from_isr(osal_sem_t s)
{
    if (s == NULL) return OSAL_E_INVAL;

    BaseType_t woken = pdFALSE;
    BaseType_t ok = xSemaphoreGiveFromISR(s->h, &woken);
    portYIELD_FROM_ISR(woken);        /* 漏掉这句 = 唤醒延迟 1 tick，偶发 */
    return (ok == pdTRUE) ? OSAL_OK : OSAL_E_BUSY;
}

uint32_t osal_sem_count(osal_sem_t s)
{
    if (s == NULL) return 0;
    return (uint32_t)uxSemaphoreGetCount(s->h);
}

/* ─────────────────────────── 事件 ─────────────────────────── */

struct osal_event {
    StaticEventGroup_t sb;
    EventGroupHandle_t h;
    char               name[PORT_NAME_LEN];
};

#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_event) <= OSAL_EVENT_MEM_BYTES, "OSAL_EVENT_MEM_BYTES too small for struct osal_event");
#endif

int osal_event_create_static(osal_event_t *out, const char *name, void *mem)
{
    if (out == NULL || mem == NULL) return OSAL_E_INVAL;

    struct osal_event *e = (struct osal_event *)mem;
    memset(e, 0, sizeof(*e));
    port_name_copy(e->name, name);

    e->h = xEventGroupCreateStatic(&e->sb);
    if (e->h == NULL) return OSAL_E_NOMEM;

    *out = e;
    return OSAL_OK;
}

int osal_event_set(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;
    (void)xEventGroupSetBits(e->h, (EventBits_t)(bits & ~1u));
    return OSAL_OK;
}

int osal_event_set_from_isr(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;

    BaseType_t woken = pdFALSE;
    (void)xEventGroupSetBitsFromISR(e->h, (EventBits_t)(bits & ~1u), &woken);
    portYIELD_FROM_ISR(woken);
    return OSAL_OK;
}

int osal_event_clear(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;
    (void)xEventGroupClearBits(e->h, (EventBits_t)bits);
    return OSAL_OK;
}

uint32_t osal_event_wait(osal_event_t e, uint32_t mask, uint8_t clear_on_exit,
                         uint8_t wait_all, uint64_t timeout_us)
{
    if (e == NULL || mask == 0) return 0;

    EventBits_t got = xEventGroupWaitBits(e->h, (EventBits_t)mask,
                                          (clear_on_exit != 0) ? pdTRUE : pdFALSE,
                                          (wait_all != 0) ? pdTRUE : pdFALSE,
                                          us_to_ticks(timeout_us));
    /* 超时返回 0（OSAL 约定），而不是位图残值 */
    if ((got & (EventBits_t)mask) == 0) return 0;
    return (uint32_t)(got & (EventBits_t)mask);
}

/* ─────────────────────────── 临界区 / 原子 / 时间 ─────────────────────────── */

static uint32_t g_crit_depth;

osal_crit_key_t osal_crit_enter(void)
{
    taskENTER_CRITICAL();
    return ++g_crit_depth;            /* key 只用于配对校验；FreeRTOS 内部管嵌套 */
}

void osal_crit_exit(osal_crit_key_t key)
{
    (void)key;
    if (g_crit_depth > 0) g_crit_depth--;
    taskEXIT_CRITICAL();
}

uint8_t osal_in_isr(void)
{
    return (ipsr_read() != 0u) ? 1u : 0u;
}

uint32_t osal_atomic_inc(volatile uint32_t *p) { return __atomic_add_fetch(p, 1u, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_dec(volatile uint32_t *p) { return __atomic_sub_fetch(p, 1u, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_or (volatile uint32_t *p, uint32_t v) { return __atomic_or_fetch(p, v, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_and(volatile uint32_t *p, uint32_t v) { return __atomic_and_fetch(p, v, __ATOMIC_SEQ_CST); }

uint32_t osal_atomic_cas(volatile uint32_t *p, uint32_t expect, uint32_t desired)
{
    uint32_t e = expect;
    __atomic_compare_exchange_n(p, &e, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return e;                        /* 等于 expect 表示成功 */
}

