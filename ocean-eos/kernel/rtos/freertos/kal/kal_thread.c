/*
 * kal_thread.c —— freertos 端口的「线程」实现（thread）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 线程 ─────────────────────────── */

struct osal_thread {
    StaticTask_t      tcb;            /* FreeRTOS 控制块：必须由我们持有 */
    TaskHandle_t      h;
    osal_thread_fn_t  fn;
    void             *arg;
    char              name[PORT_NAME_LEN];
    uint8_t           prio;
    uint32_t          stack_bytes;
    uint8_t           used;
    uint8_t           exited;         /* 已自行 osal_thread_exit() 并交给空闲任务回收 */
};

static struct osal_thread *g_threads[PORT_MAX_THREADS];

static void thread_register(struct osal_thread *t)
{
    for (int i = 0; i < PORT_MAX_THREADS; i++) {
        if (g_threads[i] == NULL) { g_threads[i] = t; return; }
    }
}

static void thread_unregister(struct osal_thread *t)
{
    for (int i = 0; i < PORT_MAX_THREADS; i++) {
        if (g_threads[i] == t) { g_threads[i] = NULL; return; }
    }
}

/* 由任务句柄反查 osal 线程对象（非 OSAL 建的线程返回 NULL） */
static struct osal_thread *thread_lookup(TaskHandle_t h)
{
    for (int i = 0; i < PORT_MAX_THREADS; i++)
        if (g_threads[i] != NULL && g_threads[i]->h == h) return g_threads[i];
    return NULL;
}

static void thread_trampoline(void *p)
{
    struct osal_thread *t = (struct osal_thread *)p;
    t->fn(t->arg);
    /* C4：线程函数不得 return。返回即违规，明确报错而不是让它跑飞。 */
    osal_panic(__FILE__, __LINE__, "thread function returned", t->name);
}

int osal_thread_create_static(osal_thread_t *out, const osal_thread_cfg_t *cfg,
                              void *stack_mem, void *tcb_mem)
{
    if (out == NULL || cfg == NULL || cfg->fn == NULL) return OSAL_E_INVAL;
    if (stack_mem == NULL || tcb_mem == NULL) return OSAL_E_INVAL;
    if (cfg->prio >= OSAL_PRIO_MAX || cfg->prio >= configMAX_PRIORITIES)
        return OSAL_E_INVAL;

    /* C2：OSAL 的栈单位是字节，FreeRTOS 按 word 计 —— 这里必须换算 */
    uint32_t words = cfg->stack_bytes / (uint32_t)sizeof(StackType_t);
    if (words < (uint32_t)configMINIMAL_STACK_SIZE) words = configMINIMAL_STACK_SIZE;

    struct osal_thread *t = (struct osal_thread *)tcb_mem;
    memset(t, 0, sizeof(*t));
    t->fn         = cfg->fn;
    t->arg        = cfg->arg;
    t->prio       = cfg->prio;
    t->stack_bytes = words * (uint32_t)sizeof(StackType_t);
    port_name_copy(t->name, cfg->name);

    /* 名称必须拷贝后传：FreeRTOS 只保存指针，传栈上字符串会悬垂（T8 用例） */
    t->h = xTaskCreateStatic(thread_trampoline, t->name, words, t, cfg->prio,
                             (StackType_t *)stack_mem, &t->tcb);
    if (t->h == NULL) return OSAL_E_NOMEM;

    t->used = 1;
    thread_register(t);
    *out = t;
    return OSAL_OK;
}

int osal_thread_delete(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    thread_unregister(t);

    /* 统一由所有者删除，不再有"自删除"路径：
     * 自删除会进 xTasksWaitingTermination 等 idle 延后回收，回收期间一旦有人
     * 复用 TCB/栈内存就崩（T7 段错误即此）。删除同步完成才可控。 */
    vTaskDelete(t->h);

    t->used = 0;
    return OSAL_OK;
}

int osal_thread_suspend(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    vTaskSuspend(t->h);
    return OSAL_OK;
}

int osal_thread_resume(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    vTaskResume(t->h);
    return OSAL_OK;
}

int osal_thread_yield(void)
{
    taskYIELD();
    return OSAL_OK;
}

int osal_thread_sleep_us(uint64_t us, uint64_t *actual_us)
{
    if (us == 0) {                    /* 语义约定：0 = 直接返回，不是 yield */
        if (actual_us) *actual_us = 0;
        return OSAL_OK;
    }

    uint64_t t0 = osal_time_us();
    vTaskDelay(us_to_ticks(us));
    if (actual_us) *actual_us = osal_time_us() - t0;
    return OSAL_OK;
}

uint8_t osal_thread_prio_get(osal_thread_t t)
{
    return (t != NULL) ? t->prio : 0;
}

int osal_thread_prio_set(osal_thread_t t, uint8_t prio)
{
    if (t == NULL || prio >= OSAL_PRIO_MAX || prio >= configMAX_PRIORITIES)
        return OSAL_E_INVAL;
    vTaskPrioritySet(t->h, prio);
    t->prio = prio;
    return OSAL_OK;
}

void osal_thread_exit(void)
{
    /* 不在任务里 vTaskDelete(NULL)。
     *
     * 原因：自删除会把自己挂到 xTasksWaitingTermination，等 idle 优先级 0 的
     * 任务延后回收；回收期间只要有人复用这块 TCB/栈内存（memset 重建），
     * 内核就会在 uxListRemove(&NULL->xStateListItem) 处段错误。
     *
     * 改成"自我挂起、由所有者删除"——这是 POSIX 端口明确支持的用法
     * （vPortCancelThread 注释：The thread has already been suspended so it
     * can be safely cancelled）。删除因此是同步的，不依赖 idle。
     * 上板同样成立：osal_thread_delete 里 vTaskDelete 立即回收，不留待清理队列。 */
    struct osal_thread *self = thread_lookup(xTaskGetCurrentTaskHandle());
    if (self != NULL) self->exited = 1;

    for (;;) vTaskSuspend(NULL);      /* 挂起后不会返回；被删时线程直接消失 */
}

osal_thread_t osal_thread_self(void)
{
    return thread_lookup(xTaskGetCurrentTaskHandle());
}

const char *osal_thread_name(osal_thread_t t)
{
    return (t != NULL) ? t->name : "";
}

int osal_thread_stat(osal_thread_t t, osal_thread_stat_t *out)
{
    if (t == NULL || out == NULL) return OSAL_E_INVAL;

    out->stack_free_min = (uint32_t)uxTaskGetStackHighWaterMark(t->h) *
                          (uint32_t)sizeof(StackType_t);
    out->cpu_pct_x100   = 0;          /* 需 configGENERATE_RUN_TIME_STATS，MVP 不启用 */
    out->ctx_switch_cnt = 0;
    return OSAL_OK;
}

