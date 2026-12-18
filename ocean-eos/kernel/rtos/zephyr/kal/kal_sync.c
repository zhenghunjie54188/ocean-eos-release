/*
 * kal_sync.c —— zephyr 端口的「同步与临界区」实现（mutex / semaphore / event / critical / atomic）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 互斥量 ─────────────────────────── */

struct osal_mutex {
    struct k_mutex km;
    char           name[NAME_LEN];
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
    name_copy(m->name, name);

    if (k_mutex_init(&m->km) != 0) return OSAL_E_STATE;

    *out = m;
    return OSAL_OK;
}

int osal_mutex_lock(osal_mutex_t m, uint64_t timeout_us)
{
    if (m == NULL) return OSAL_E_INVAL;
    if (k_is_in_isr()) return OSAL_E_STATE;      /* C5：互斥量不得在 ISR 用 */

    int rc = k_mutex_lock(&m->km, us_to_timeout(timeout_us));
    switch (rc) {
    case 0:         return OSAL_OK;
    case -EAGAIN:   return OSAL_E_TIMEOUT;
    case -EDEADLK:  return OSAL_E_STATE;         /* 递归加锁：Zephyr 不支持 */
    case -EINVAL:   return OSAL_E_INVAL;
    default:        return OSAL_E_STATE;
    }
}

int osal_mutex_unlock(osal_mutex_t m)
{
    if (m == NULL) return OSAL_E_INVAL;
    return (k_mutex_unlock(&m->km) == 0) ? OSAL_OK : OSAL_E_PERM;
}

int osal_mutex_delete(osal_mutex_t m)
{
    if (m == NULL) return OSAL_E_INVAL;
    return OSAL_OK;      /* Zephyr 无 destroy：静态对象生命周期到关机 */
}

/* ─────────────────────────── 信号量 ─────────────────────────── */

struct osal_sem {
    struct k_sem ks;
    uint32_t     max;        /* k_sem 不暴露上限，自己记，用于 post 的满判断 */
    char         name[NAME_LEN];
};

#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_sem) <= OSAL_SEM_MEM_BYTES, "OSAL_SEM_MEM_BYTES too small for struct osal_sem");
#endif

int osal_sem_create_static(osal_sem_t *out, const char *name,
                           uint32_t initial, uint32_t max, void *mem)
{
    if (out == NULL || mem == NULL)     return OSAL_E_INVAL;
    if (max != 0 && initial > max)      return OSAL_E_INVAL;

    struct osal_sem *s = (struct osal_sem *)mem;
    memset(s, 0, sizeof(*s));
    name_copy(s->name, name);
    s->max = max;

    if (k_sem_init(&s->ks, initial, (max != 0) ? max : UINT32_MAX) != 0)
        return OSAL_E_STATE;

    *out = s;
    return OSAL_OK;
}

int osal_sem_wait(osal_sem_t s, uint64_t timeout_us)
{
    if (s == NULL) return OSAL_E_INVAL;
    if (k_is_in_isr()) return OSAL_E_PERM;       /* C5 */

    return (k_sem_take(&s->ks, us_to_timeout(timeout_us)) == 0)
           ? OSAL_OK : OSAL_E_TIMEOUT;
}

int osal_sem_post(osal_sem_t s)
{
    if (s == NULL) return OSAL_E_INVAL;
    if (s->max != 0 && k_sem_count_get(&s->ks) >= s->max) return OSAL_E_BUSY;
    k_sem_give(&s->ks);
    return OSAL_OK;
}

int osal_sem_post_from_isr(osal_sem_t s)
{
    if (s == NULL) return OSAL_E_INVAL;
    /* k_sem_give 本身 ISR 安全；这里不做满判断 —— 中断里没有可回退的路径，
     * 判断与 give 之间被打断反而会漏计。 */
    k_sem_give(&s->ks);
    return OSAL_OK;
}

uint32_t osal_sem_count(osal_sem_t s)
{
    return (s != NULL) ? k_sem_count_get(&s->ks) : 0;
}

/* ─────────────────────────── 事件 ─────────────────────────── */

/*
 * 位图 + 变更通知信号量。
 *
 * 为什么不用 k_condvar：condvar 需要额外 Kconfig，而且 wait 必须持有互斥量，
 * 而 osal_event_set_from_isr 要能在中断里改位图 —— 中断里不能拿互斥量。
 * 这里改成：位图由 irq_lock 保护（ISR 里同样合法），变更用 k_sem 通知。
 * 检查位图与 take 信号量之间即使插入一次 set，信号量也仍有计数，
 * 不会丢唤醒。
 */
struct osal_event {
    struct k_sem chg;
    uint32_t     bits;
    char         name[NAME_LEN];
};

#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_event) <= OSAL_EVENT_MEM_BYTES, "OSAL_EVENT_MEM_BYTES too small for struct osal_event");
#endif

int osal_event_create_static(osal_event_t *out, const char *name, void *mem)
{
    if (out == NULL || mem == NULL) return OSAL_E_INVAL;

    struct osal_event *e = (struct osal_event *)mem;
    memset(e, 0, sizeof(*e));
    name_copy(e->name, name);

    if (k_sem_init(&e->chg, 0, UINT32_MAX) != 0) return OSAL_E_STATE;

    *out = e;
    return OSAL_OK;
}

static int event_set_common(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;

    unsigned int key = irq_lock();
    e->bits |= (bits & ~1u);          /* bit0 保留：0 表示超时无事件 */
    irq_unlock(key);

    k_sem_give(&e->chg);
    return OSAL_OK;
}

int osal_event_set(osal_event_t e, uint32_t bits)
{
    return event_set_common(e, bits);
}

int osal_event_set_from_isr(osal_event_t e, uint32_t bits)
{
    /* 位图用 irq_lock 保护、通知用 k_sem_give，两者在 ISR 中都合法，
     * 所以这里与普通版本同一条路径（native 也这么处理，但那边是因为没有 ISR）。 */
    return event_set_common(e, bits);
}

int osal_event_clear(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;

    unsigned int key = irq_lock();
    e->bits &= ~bits;
    irq_unlock(key);
    return OSAL_OK;
}

uint32_t osal_event_wait(osal_event_t e, uint32_t mask, uint8_t clear_on_exit,
                         uint8_t wait_all, uint64_t timeout_us)
{
    if (e == NULL || mask == 0) return 0;

    k_timeout_t to = us_to_timeout(timeout_us);

    for (;;) {
        unsigned int key = irq_lock();
        uint32_t hit = e->bits & mask;
        int ready = wait_all ? (hit == mask) : (hit != 0);
        if (ready) {
            if (clear_on_exit) e->bits &= ~mask;
            irq_unlock(key);
            return hit;
        }
        irq_unlock(key);

        if (timeout_us == 0) return 0;
        if (k_sem_take(&e->chg, to) != 0) return 0;    /* 超时 */
    }
}

/* ─────────────────────────── 临界区与原子 ─────────────────────────── */

/*
 * irq_lock 本身可递归（官方文档：每次调用配一个 key，LIFO 释放），
 * 但**它的返回值不能直接当 OSAL 的 key 用**：
 *   irq_lock() 返回的是"进入前的状态"，第一次为 1（原本开中断），
 *   嵌套的第二、三次返回 0。而 C9 约定 key 为 0 表示无效，
 *   T4 也明确断言 key 非 0（实测就是栽在这里：k2/k3 都是 0）。
 *
 * 所以自己记深度：key = 深度（1 起，与 native 端口一致），
 * 原始的 irq key 按深度存进小栈，退出时按 LIFO 取回。
 *
 * 深度上限 16：C9 只要求支持嵌套，三层已是常见上限；超限属于编程错误，
 * 直接 panic 比静默用错 key 更安全。
 * 注意：这个深度是全局的，在单核下成立（irq_lock 期间没有别的线程能跑）。
 * 若将来上 SMP，需要改成 per-CPU 或 per-thread。
 */
#define CRIT_MAX_DEPTH 16u

static unsigned int      g_crit_keys[CRIT_MAX_DEPTH];
static volatile uint32_t g_crit_depth;

osal_crit_key_t osal_crit_enter(void)
{
    unsigned int k = irq_lock();
    uint32_t d = g_crit_depth;

    OSAL_ASSERT_MSG(d < CRIT_MAX_DEPTH, "critical section nesting too deep");

    g_crit_keys[d] = k;
    g_crit_depth = d + 1u;
    return d + 1u;
}

void osal_crit_exit(osal_crit_key_t key)
{
    uint32_t d = (uint32_t)key;

    /* key 非法（0 或越界）说明调用方没有按 LIFO 配对，直接返回不猜测 */
    if (d == 0u || d > CRIT_MAX_DEPTH) return;

    g_crit_depth = d - 1u;
    irq_unlock(g_crit_keys[d - 1u]);
}

uint8_t osal_in_isr(void)
{
    return k_is_in_isr() ? 1u : 0u;
}

uint32_t osal_atomic_inc(volatile uint32_t *p) { return __atomic_add_fetch(p, 1u, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_dec(volatile uint32_t *p) { return __atomic_sub_fetch(p, 1u, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_or (volatile uint32_t *p, uint32_t v) { return __atomic_or_fetch(p, v, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_and(volatile uint32_t *p, uint32_t v) { return __atomic_and_fetch(p, v, __ATOMIC_SEQ_CST); }

uint32_t osal_atomic_cas(volatile uint32_t *p, uint32_t expect, uint32_t desired)
{
    uint32_t e = expect;
    __atomic_compare_exchange_n(p, &e, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return e;       /* 返回交换前的实际值：等于 expect 表示成功 */
}

