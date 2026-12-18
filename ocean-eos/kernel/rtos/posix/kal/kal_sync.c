/*
 * kal_sync.c —— posix 端口的「同步与临界区」实现（mutex / semaphore / event / critical / atomic）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 互斥量 ─────────────────────────── */

struct osal_mutex {
    pthread_mutex_t m;
    char            name[NAME_LEN];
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

    struct osal_mutex *o = (struct osal_mutex *)mem;
    memset(o, 0, sizeof(*o));
    PORT_NAME_COPY(o->name, name);

    pthread_mutexattr_t a;
    if (pthread_mutexattr_init(&a) != 0) return OSAL_E_STATE;
    pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);   /* 优先级继承 */
    int rc = pthread_mutex_init(&o->m, &a);
    pthread_mutexattr_destroy(&a);
    if (rc != 0) return map_pthread(rc, 0);

    *out = o;
    return OSAL_OK;
}

int osal_mutex_lock(osal_mutex_t m, uint64_t timeout_us)
{
    if (m == NULL) return OSAL_E_INVAL;
    if (osal_in_isr()) return OSAL_E_STATE;      /* 互斥量不得在 ISR 用 */

    if (timeout_us == OSAL_WAIT_FOREVER)
        return map_pthread(pthread_mutex_lock(&m->m), 0);

    if (timeout_us == 0) {
        int rc = pthread_mutex_trylock(&m->m);
        return (rc == 0) ? OSAL_OK : OSAL_E_TIMEOUT;
    }

    /* pthread_mutex_timedlock 只支持 CLOCK_REALTIME，故这里用实时时钟换算 */
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t add = timeout_us;
    ts.tv_sec  += (time_t)(add / 1000000ull);
    ts.tv_nsec += (long)((add % 1000000ull) * 1000ull);
    if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }

    return map_pthread(pthread_mutex_timedlock(&m->m, &ts), 1);
}

int osal_mutex_unlock(osal_mutex_t m)
{
    if (m == NULL) return OSAL_E_INVAL;
    return map_pthread(pthread_mutex_unlock(&m->m), 0);
}

int osal_mutex_delete(osal_mutex_t m)
{
    if (m == NULL) return OSAL_E_INVAL;
    return map_pthread(pthread_mutex_destroy(&m->m), 0);
}

/* ─────────────────────────── 信号量 ─────────────────────────── */

struct osal_sem {
    pthread_mutex_t m;
    pthread_cond_t  c;
    uint32_t        count;
    uint32_t        max;
    char            name[NAME_LEN];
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
    PORT_NAME_COPY(s->name, name);
    s->count = initial;
    s->max   = max;

    if (pthread_mutex_init(&s->m, NULL) != 0) return OSAL_E_STATE;
    if (cond_init_mono(&s->c) != OSAL_OK) { pthread_mutex_destroy(&s->m); return OSAL_E_STATE; }

    *out = s;
    return OSAL_OK;
}

static int sem_wait_common(osal_sem_t s, uint64_t timeout_us)
{
    if (s == NULL) return OSAL_E_INVAL;

    pthread_mutex_lock(&s->m);

    if (timeout_us == 0) {
        if (s->count > 0) { s->count--; pthread_mutex_unlock(&s->m); return OSAL_OK; }
        pthread_mutex_unlock(&s->m);
        return OSAL_E_TIMEOUT;
    }

    if (timeout_us == OSAL_WAIT_FOREVER) {
        while (s->count == 0) pthread_cond_wait(&s->c, &s->m);
        s->count--;
        pthread_mutex_unlock(&s->m);
        return OSAL_OK;
    }

    struct timespec ts;
    abs_mono(timeout_us, &ts);
    while (s->count == 0) {
        int rc = pthread_cond_timedwait(&s->c, &s->m, &ts);
        if (rc == ETIMEDOUT) { pthread_mutex_unlock(&s->m); return OSAL_E_TIMEOUT; }
        if (rc != 0)         { pthread_mutex_unlock(&s->m); return map_pthread(rc, 1); }
    }
    s->count--;
    pthread_mutex_unlock(&s->m);
    return OSAL_OK;
}

int osal_sem_wait(osal_sem_t s, uint64_t timeout_us)
{
    if (osal_in_isr()) return OSAL_E_PERM;
    return sem_wait_common(s, timeout_us);
}

static int sem_post_common(osal_sem_t s)
{
    if (s == NULL) return OSAL_E_INVAL;
    pthread_mutex_lock(&s->m);
    if (s->max != 0 && s->count >= s->max) {
        pthread_mutex_unlock(&s->m);
        return OSAL_E_BUSY;
    }
    s->count++;
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
    return OSAL_OK;
}

int osal_sem_post(osal_sem_t s)
{
    return sem_post_common(s);
}

int osal_sem_post_from_isr(osal_sem_t s)
{
    return sem_post_common(s);      /* native 无 ISR，等价实现（见文件头第 3 条） */
}

uint32_t osal_sem_count(osal_sem_t s)
{
    if (s == NULL) return 0;
    pthread_mutex_lock(&s->m);
    uint32_t n = s->count;
    pthread_mutex_unlock(&s->m);
    return n;
}

/* ─────────────────────────── 事件 ─────────────────────────── */

struct osal_event {
    pthread_mutex_t m;
    pthread_cond_t  c;
    uint32_t        bits;
    char            name[NAME_LEN];
};

#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct osal_event) <= OSAL_EVENT_MEM_BYTES, "OSAL_EVENT_MEM_BYTES too small for struct osal_event");
#endif

int osal_event_create_static(osal_event_t *out, const char *name, void *mem)
{
    if (out == NULL || mem == NULL) return OSAL_E_INVAL;

    struct osal_event *e = (struct osal_event *)mem;
    memset(e, 0, sizeof(*e));
    PORT_NAME_COPY(e->name, name);

    if (pthread_mutex_init(&e->m, NULL) != 0) return OSAL_E_STATE;
    if (cond_init_mono(&e->c) != OSAL_OK) { pthread_mutex_destroy(&e->m); return OSAL_E_STATE; }

    *out = e;
    return OSAL_OK;
}

static int event_set_common(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;
    pthread_mutex_lock(&e->m);
    e->bits |= bits & ~1u;          /* bit0 保留 */
    pthread_cond_broadcast(&e->c);
    pthread_mutex_unlock(&e->m);
    return OSAL_OK;
}

int osal_event_set(osal_event_t e, uint32_t bits)
{
    return event_set_common(e, bits);
}

int osal_event_set_from_isr(osal_event_t e, uint32_t bits)
{
    return event_set_common(e, bits);
}

int osal_event_clear(osal_event_t e, uint32_t bits)
{
    if (e == NULL) return OSAL_E_INVAL;
    pthread_mutex_lock(&e->m);
    e->bits &= ~bits;
    pthread_mutex_unlock(&e->m);
    return OSAL_OK;
}

uint32_t osal_event_wait(osal_event_t e, uint32_t mask, uint8_t clear_on_exit,
                         uint8_t wait_all, uint64_t timeout_us)
{
    if (e == NULL || mask == 0) return 0;

    pthread_mutex_lock(&e->m);

    struct timespec ts;
    if (timeout_us != OSAL_WAIT_FOREVER) abs_mono(timeout_us, &ts);

    for (;;) {
        uint32_t hit = e->bits & mask;
        int ready = wait_all ? (hit == mask) : (hit != 0);
        if (ready) {
            if (clear_on_exit) e->bits &= ~mask;
            pthread_mutex_unlock(&e->m);
            return hit;
        }
        if (timeout_us == 0) { pthread_mutex_unlock(&e->m); return 0; }
        if (timeout_us == OSAL_WAIT_FOREVER) {
            pthread_cond_wait(&e->c, &e->m);
        } else {
            int rc = pthread_cond_timedwait(&e->c, &e->m, &ts);
            if (rc == ETIMEDOUT) { pthread_mutex_unlock(&e->m); return 0; }
        }
    }
}

/* ─────────────────────────── 临界区与原子 ─────────────────────────── */

/* 临界区用递归互斥：支持 C9 要求的 LIFO 嵌套。
   用 pthread_once 惰性初始化，避免依赖 glibc 专有的 *_INITIALIZER_NP 宏。 */
static pthread_mutex_t g_crit_mutex;
static pthread_once_t  g_crit_once = PTHREAD_ONCE_INIT;
static uint32_t        g_crit_depth;

static void crit_mutex_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_crit_mutex, &a);
    pthread_mutexattr_destroy(&a);
}

osal_crit_key_t osal_crit_enter(void)
{
    pthread_once(&g_crit_once, crit_mutex_init);
    pthread_mutex_lock(&g_crit_mutex);
    return ++g_crit_depth;          /* key 仅用于校验配对，native 无中断屏蔽 */
}

void osal_crit_exit(osal_crit_key_t key)
{
    (void)key;
    if (g_crit_depth > 0) g_crit_depth--;
    pthread_mutex_unlock(&g_crit_mutex);
}

uint8_t osal_in_isr(void)
{
    return 0;                       /* native 无中断上下文 */
}

uint32_t osal_atomic_inc(volatile uint32_t *p) { return __atomic_add_fetch(p, 1u, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_dec(volatile uint32_t *p) { return __atomic_sub_fetch(p, 1u, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_or (volatile uint32_t *p, uint32_t v) { return __atomic_or_fetch(p, v, __ATOMIC_SEQ_CST); }
uint32_t osal_atomic_and(volatile uint32_t *p, uint32_t v) { return __atomic_and_fetch(p, v, __ATOMIC_SEQ_CST); }

uint32_t osal_atomic_cas(volatile uint32_t *p, uint32_t expect, uint32_t desired)
{
    uint32_t e = expect;
    __atomic_compare_exchange_n(p, &e, desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return e;                       /* 返回交换前的实际值：等于 expect 表示成功 */
}

