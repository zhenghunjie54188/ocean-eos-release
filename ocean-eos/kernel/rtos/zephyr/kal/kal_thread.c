/*
 * kal_thread.c —— zephyr 端口的「线程」实现（thread）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 线程 ─────────────────────────── */

struct osal_thread {
    struct k_thread   zt;            /* 必须放首位：k_thread 要求指针对齐 */
    char              name[NAME_LEN];
    uint8_t           prio;
    uint8_t           alive;         /* 1 = 线程体在执行（自维护，见文件头第 5 条） */
    uint32_t          stack_bytes;
    osal_thread_fn_t  fn;
    void             *arg;
};

static void thread_tramp(void *p1, void *p2, void *p3)
{
    struct osal_thread *t = (struct osal_thread *)p1;
    (void)p2; (void)p3;

#if defined(CONFIG_THREAD_CUSTOM_DATA)
    /* 让 osal_thread_exit 能反查到"自己是谁"：线程自己调 exit 时，
     * 我们也得把 alive 清掉，否则主线程随后对它调 prio_set 会碰到
     * 一个已终止的 k_thread（见 osal_thread_prio_set 的说明）。 */
    k_thread_custom_data_set(t);
#endif

    t->alive = 1;
    t->fn(t->arg);

    /* C4：线程函数返回即违规，必须明确报错。
     * 与 native / FreeRTOS 端口保持一致（两边都是 panic），
     * 否则 T7 只在其中一个端口成立。 */
    t->alive = 0;
    osal_panic(__FILE__, __LINE__, "thread function returned", t->name);
}

int osal_thread_create_static(osal_thread_t *out, const osal_thread_cfg_t *cfg,
                              void *stack_mem, void *tcb_mem)
{
    if (out == NULL || cfg == NULL || cfg->fn == NULL) return OSAL_E_INVAL;
    if (tcb_mem == NULL || stack_mem == NULL)          return OSAL_E_INVAL;
    if (cfg->prio >= OSAL_PRIO_MAX)                    return OSAL_E_INVAL;
    if (cfg->stack_bytes == 0)                         return OSAL_E_INVAL;

    struct osal_thread *t = (struct osal_thread *)tcb_mem;
    memset(t, 0, sizeof(*t));
    name_copy(t->name, cfg->name);
    t->prio        = cfg->prio;
    t->stack_bytes = cfg->stack_bytes;
    t->fn          = cfg->fn;
    t->arg         = cfg->arg;

    /*
     * 直接用调用者的内存当栈。
     *
     * Zephyr 内部会做 Z_THREAD_STACK_BUFFER(stack) = stack + K_THREAD_STACK_RESERVED，
     * 也就是从给的内存**头部**跳过保留区。native_sim 默认 K_THREAD_STACK_RESERVED=0，
     * 所以这 64 KB 全部可用；即使某个配置下 >0，少用头部几十字节也无碍
     * （用例的栈缓冲是 64 KB，请求值最大 64 KB —— 这里传的是请求值本身）。
     */
    k_tid_t tid = k_thread_create(&t->zt, (k_thread_stack_t *)stack_mem,
                                  (size_t)cfg->stack_bytes,
                                  thread_tramp, t, NULL, NULL,
                                  to_z_prio(cfg->prio), 0, K_NO_WAIT);
    if (tid == NULL) return OSAL_E_NOMEM;

#if defined(CONFIG_THREAD_NAME)
    (void)k_thread_name_set(&t->zt, t->name);
#endif

    *out = t;
    return OSAL_OK;
}

int osal_thread_delete(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    /* 对已终止的线程 abort 是安全的（返回 -EINVAL），用例里常见：
     * 线程自己 osal_thread_exit 之后，主线程再 delete。 */
    (void)k_thread_abort(&t->zt);
    t->alive = 0;
    return OSAL_OK;
}

int osal_thread_suspend(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    k_thread_suspend(&t->zt);
    return OSAL_OK;
}

int osal_thread_resume(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    k_thread_resume(&t->zt);        /* 只对 k_thread_suspend 挂起的线程有效 */
    return OSAL_OK;
}

int osal_thread_yield(void)
{
    k_yield();
    return OSAL_OK;
}

int osal_thread_sleep_us(uint64_t us, uint64_t *actual_us)
{
    if (us == 0) {
        if (actual_us) *actual_us = 0;
        return OSAL_OK;
    }

    uint64_t t0 = (uint64_t)k_uptime_get() * 1000ull;

    /* k_msleep 以 tick 为单位，余下的微秒用 k_busy_wait 补齐。
     * 不用 k_usleep：它在部分配置下不可用，而 k_msleep + k_busy_wait 恒在。 */
    uint64_t ms  = us / 1000ull;
    uint32_t rem = (uint32_t)(us % 1000ull);

    if (ms > 0) k_msleep((int32_t)((ms > (uint64_t)INT32_MAX) ? INT32_MAX : ms));
    if (rem > 0) k_busy_wait(rem);

    if (actual_us) *actual_us = (uint64_t)k_uptime_get() * 1000ull - t0;
    return OSAL_OK;
}

uint8_t osal_thread_prio_get(osal_thread_t t)
{
    return (t != NULL) ? t->prio : 0;
}

int osal_thread_prio_set(osal_thread_t t, uint8_t prio)
{
    if (t == NULL)                return OSAL_E_INVAL;
    if (prio >= OSAL_PRIO_MAX)    return OSAL_E_INVAL;

    /* 只对还活着的线程动调度器。T1 是在线程退出之后逐档回读优先级的，
     * 对已终止的 k_thread 调 k_thread_priority_set 会碰到内核内部的
     * ready_q 操作，不安全（native 端口"只记录"恰好绕过了这个问题，
     * 但那是碰巧，不是设计）。 */
    if (t->alive) {
        k_thread_priority_set(&t->zt, to_z_prio(prio));
    }
    t->prio = prio;
    return OSAL_OK;
}

void osal_thread_exit(void)
{
#if defined(CONFIG_THREAD_CUSTOM_DATA)
    struct osal_thread *self = (struct osal_thread *)k_thread_custom_data_get();
    if (self != NULL) self->alive = 0;
#endif
    k_thread_abort(k_current_get());
    __builtin_unreachable();
}

osal_thread_t osal_thread_self(void)
{
    return NULL;    /* 见文件头第 5 条 */
}

const char *osal_thread_name(osal_thread_t t)
{
    return (t != NULL) ? t->name : "";
}

int osal_thread_stat(osal_thread_t t, osal_thread_stat_t *out)
{
    if (t == NULL || out == NULL) return OSAL_E_INVAL;
    memset(out, 0, sizeof(*out));

#if defined(CONFIG_THREAD_STACK_INFO)
    size_t unused = 0;
    if (k_thread_stack_space_get(&t->zt, &unused) != 0) return OSAL_E_NOSYS;
    out->stack_free_min = (uint32_t)unused;
    return OSAL_OK;
#else
    return OSAL_E_NOSYS;
#endif
}

