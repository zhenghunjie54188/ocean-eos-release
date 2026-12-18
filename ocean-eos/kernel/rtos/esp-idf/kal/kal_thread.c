/*
 * kal_thread.c —— ESP-IDF 端口的「线程」实现
 *
 * 内存布局（与 ARM 端口不同，原因写在这里）：IDF 5.2 的 StaticTask_t（TCB）
 * 超过 foundation/src/task.c 给每任务预留的 256 B 槽（实测编译期断言失败），
 * 而"上层不改"是硬约束。所以本端口自己用静态池 g_tcb_pool 放 TCB 与簿记结构，
 * 调用方 tcb_mem 仅按契约做非空校验、不再被写入。池容量仍是 PORT_MAX_THREADS（8）；
 * 槽由 osal_thread_delete 归还。
 *
 * 栈：OSAL 单位字节；IDF 的 StackType_t 是 uint8_t，xTaskCreateStatic 的
 * 深度参数也是字节，换算后 words == bytes。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 线程 ─────────────────────────── */

struct osal_thread {
    StaticTask_t *tcb;          /* 指向调用方 tcb_mem（只放控制块） */
    TaskHandle_t  h;
    osal_thread_fn_t fn;
    void         *arg;
    char          name[PORT_NAME_LEN];
    uint32_t      stack_bytes;
    uint8_t       prio;
    uint8_t       used;
    uint8_t       exited;
};

static struct osal_thread g_ports[PORT_MAX_THREADS];
static StaticTask_t       g_tcb_pool[PORT_MAX_THREADS];   /* 本端口自有 TCB 池 */

static struct osal_thread *port_lookup(TaskHandle_t h)
{
    if (h == NULL) return NULL;
    for (int i = 0; i < PORT_MAX_THREADS; i++)
        if (g_ports[i].used && g_ports[i].h == h) return &g_ports[i];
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

    int slot = -1;
    for (int i = 0; i < PORT_MAX_THREADS; i++) {
        if (!g_ports[i].used) { slot = i; break; }
    }
    if (slot < 0) return OSAL_E_NOMEM;
    struct osal_thread *t = &g_ports[slot];

    /* C2：OSAL 栈单位是字节；IDF 的 StackType_t 为 uint8_t，words == bytes */
    uint32_t words = cfg->stack_bytes / (uint32_t)sizeof(StackType_t);
    if (words < (uint32_t)configMINIMAL_STACK_SIZE) words = configMINIMAL_STACK_SIZE;

    memset(t, 0, sizeof(*t));
    (void)tcb_mem;                    /* 契约要求非空（上面已验）；IDF 的 TCB 用自有池 */
    t->tcb         = &g_tcb_pool[slot];
    t->fn          = cfg->fn;
    t->arg         = cfg->arg;
    t->prio        = cfg->prio;
    t->stack_bytes = words * (uint32_t)sizeof(StackType_t);
    port_name_copy(t->name, cfg->name);

    /* 名称必须拷贝后传：FreeRTOS 只保存指针，传栈上字符串会悬垂 */
    t->h = xTaskCreateStatic(thread_trampoline, t->name, words, t, cfg->prio,
                             (StackType_t *)stack_mem, t->tcb);
    if (t->h == NULL) return OSAL_E_NOMEM;

    t->used = 1;
    *out = t;
    return OSAL_OK;
}

int osal_thread_delete(osal_thread_t t)
{
    if (t == NULL) return OSAL_E_INVAL;
    vTaskDelete(t->h);
    t->used = 0;
    t->h    = NULL;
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
    /* 与 ARM 端口一致：不在任务里 vTaskDelete(NULL)，改为自我挂起由所有者删除 */
    struct osal_thread *self = port_lookup(xTaskGetCurrentTaskHandle());
    if (self != NULL) self->exited = 1;

    for (;;) vTaskSuspend(NULL);
}

osal_thread_t osal_thread_self(void)
{
    return port_lookup(xTaskGetCurrentTaskHandle());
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
    out->cpu_pct_x100   = 0;
    out->ctx_switch_cnt = 0;
    return OSAL_OK;
}
