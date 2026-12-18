/*
 * kal_thread.c —— posix 端口的「线程」实现（thread）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 线程 ─────────────────────────── */

struct osal_thread {
    pthread_t        tid;
    char             name[NAME_LEN];
    uint8_t          prio;
    uint32_t         stack_bytes;
    osal_thread_fn_t fn;
    void            *arg;
    volatile int     running;
};

static void *thread_trampoline(void *p)
{
    struct osal_thread *t = (struct osal_thread *)p;

    pthread_setname_np(pthread_self(), t->name);
    t->running = 1;

    t->fn(t->arg);

    /* C4：线程函数返回即违规，**必须报错**。
     *
     * 以前这里直接 pthread_exit 收尾（"避免跑飞"），结果是：
     *   native 上安静退出、FreeRTOS 上 osal_panic —— 两个端口行为不一致，
     *   T7 这类用例只在其中一侧成立。这类差异是最难查的一类。
     * 现在两侧都报错：生产环境 panic→abort（fail-fast），
     * 测试可以用强符号接管 osal_panic 来验证"报错之后系统仍可用"。 */
    t->running = 0;
    osal_panic(__FILE__, __LINE__, "thread function returned", t->name);

    /* osal_panic 在公共头里不标 noreturn（C99 无 _Noreturn，标 GNU 扩展会被
     * check_c99 拦下）；这里显式返回，避免 -Werror=return-type。 */
    return NULL;
}

int osal_thread_create_static(osal_thread_t *out, const osal_thread_cfg_t *cfg,
                              void *stack_mem, void *tcb_mem)
{
    if (out == NULL || cfg == NULL || cfg->fn == NULL || tcb_mem == NULL)
        return OSAL_E_INVAL;
    if (cfg->prio >= OSAL_PRIO_MAX)
        return OSAL_E_INVAL;
    if (stack_mem == NULL)
        return OSAL_E_INVAL;   /* 静态分配语义：栈内存必须由调用者给 */

    struct osal_thread *t = (struct osal_thread *)tcb_mem;
    memset(t, 0, sizeof(*t));
    PORT_NAME_COPY(t->name, cfg->name);
    t->prio        = cfg->prio;
    t->stack_bytes = cfg->stack_bytes;
    t->fn          = cfg->fn;
    t->arg         = cfg->arg;

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) return OSAL_E_STATE;

    /* 栈大小：低于 PTHREAD_STACK_MIN 时抬到最小值，避免 EINVAL */
    size_t want = (size_t)cfg->stack_bytes;
    if (want < (size_t)PTHREAD_STACK_MIN) want = (size_t)PTHREAD_STACK_MIN;
    pthread_attr_setstacksize(&attr, want);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_JOINABLE);

    int rc = pthread_create(&t->tid, &attr, thread_trampoline, t);
    pthread_attr_destroy(&attr);

    if (rc != 0) return map_pthread(rc, 0);

    *out = t;
    return OSAL_OK;
}

int osal_thread_delete(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    pthread_cancel(t->tid);          /* 先取消阻塞点 */
    pthread_join(t->tid, NULL);
    t->running = 0;
    return OSAL_OK;
}

int osal_thread_suspend(osal_thread_t t)
{
    (void)t;
    return OSAL_E_NOSYS;             /* pthread 无标准 suspend */
}

int osal_thread_resume(osal_thread_t t)
{
    (void)t;
    return OSAL_E_NOSYS;
}

int osal_thread_yield(void)
{
    sched_yield();
    return OSAL_OK;
}

int osal_thread_sleep_us(uint64_t us, uint64_t *actual_us)
{
    if (us == 0) {                   /* 语义约定：0 = 直接返回，不是 yield */
        if (actual_us) *actual_us = 0;
        return OSAL_OK;
    }

    uint64_t t0 = now_us_mono();
    struct timespec req;
    req.tv_sec  = (time_t)(us / 1000000ull);
    req.tv_nsec = (long)((us % 1000000ull) * 1000ull);

    struct timespec rem;
    while (nanosleep(&req, &rem) != 0) {
        if (errno != EINTR) return OSAL_E_STATE;
        req = rem;                   /* 被信号打断，续睡剩余 */
    }

    if (actual_us) *actual_us = now_us_mono() - t0;
    return OSAL_OK;
}

uint8_t osal_thread_prio_get(osal_thread_t t)
{
    return (t != NULL) ? t->prio : 0;
}

int osal_thread_prio_set(osal_thread_t t, uint8_t prio)
{
    if (t == NULL) return OSAL_E_INVAL;
    if (prio >= OSAL_PRIO_MAX) return OSAL_E_INVAL;
    t->prio = prio;                  /* 仅记录：SCHED_OTHER 下优先级不生效 */
    return OSAL_OK;
}

void osal_thread_exit(void)
{
    pthread_exit(NULL);
}

osal_thread_t osal_thread_self(void)
{
    /* osal_thread_t 是由调用者内存构造的，self 无法反查 —— 返回 NULL 是
       明确契约，调用方应把句柄显式传给需要的接口。 */
    return NULL;
}

const char *osal_thread_name(osal_thread_t t)
{
    return (t != NULL) ? t->name : "";
}

int osal_thread_stat(osal_thread_t t, osal_thread_stat_t *out)
{
    if (t == NULL || out == NULL) return OSAL_E_INVAL;
    memset(out, 0, sizeof(*out));
    /* posix 线程栈由 glibc 分配、且无高水位统计接口：按 KAL 契约返回 NOSYS，
     * 不再把"请求值"伪装成"剩余量"（D-12：诊断数字必须可信）。 */
    return OSAL_E_NOSYS;
}

