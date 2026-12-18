/*
 * kal_ipc.c —— freertos 端口的「IPC」实现（queue / memory pool）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 消息队列 ─────────────────────────── */

struct osal_queue {
    StaticQueue_t sb;
    QueueHandle_t h;
    uint32_t      item_size;
    uint32_t      depth;
    char          name[PORT_NAME_LEN];
};

int osal_queue_create_static(osal_queue_t *out, const char *name,
                             uint32_t item_size, uint32_t depth, void *mem)
{
    if (out == NULL || mem == NULL || item_size == 0 || depth == 0) return OSAL_E_INVAL;

    /* mem 布局：[控制块][队列存储区]，由调用者按需给足 */
    struct osal_queue *q = (struct osal_queue *)mem;
    memset(q, 0, sizeof(*q));
    port_name_copy(q->name, name);
    q->item_size = item_size;
    q->depth     = depth;

    uint8_t *storage = (uint8_t *)mem + ((sizeof(struct osal_queue) + 15u) & ~15u);
    q->h = xQueueCreateStatic(depth, item_size, storage, &q->sb);
    if (q->h == NULL) return OSAL_E_NOMEM;

    *out = q;
    return OSAL_OK;
}

int osal_queue_put(osal_queue_t q, const void *item, uint64_t timeout_us)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    if (osal_in_isr()) return OSAL_E_PERM;

    if (xQueueSend(q->h, item, us_to_ticks(timeout_us)) != pdTRUE)
        return (timeout_us == 0) ? OSAL_E_BUSY : OSAL_E_TIMEOUT;
    return OSAL_OK;
}

int osal_queue_put_from_isr(osal_queue_t q, const void *item)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;

    BaseType_t woken = pdFALSE;
    /* ISR 内必须 K_NO_WAIT：满则返回 BUSY（对应 FreeRTOS 的 0 超时） */
    BaseType_t ok = xQueueSendFromISR(q->h, item, &woken);
    portYIELD_FROM_ISR(woken);
    return (ok == pdTRUE) ? OSAL_OK : OSAL_E_BUSY;
}

int osal_queue_get(osal_queue_t q, void *item, uint64_t timeout_us)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    if (osal_in_isr()) return OSAL_E_PERM;

    if (xQueueReceive(q->h, item, us_to_ticks(timeout_us)) != pdTRUE)
        return OSAL_E_TIMEOUT;
    return OSAL_OK;
}

int osal_queue_peek(osal_queue_t q, void *item)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    return (xQueuePeek(q->h, item, 0) == pdTRUE) ? OSAL_OK : OSAL_E_TIMEOUT;
}

uint32_t osal_queue_count(osal_queue_t q)
{
    return (q != NULL) ? (uint32_t)uxQueueMessagesWaiting(q->h) : 0;
}

int osal_queue_reset(osal_queue_t q)
{
    if (q == NULL) return OSAL_E_INVAL;
    return (xQueueReset(q->h) == pdPASS) ? OSAL_OK : OSAL_E_STATE;
}

/* ─────────────────────────── 固定块内存池 ─────────────────────────── */

/*
 * 用计数信号量当"空闲块计数器"，配合自由链表。
 * 链表操作必须在临界区内完成——否则两个任务同时 alloc 会拿到同一块。
 */
struct osal_mpool {
    StaticSemaphore_t sb;
    SemaphoreHandle_t sem;
    uint8_t          *base;
    uint32_t          block_size;
    uint32_t          block_count;
    uint32_t          free_n;
    uint8_t         **freelist;
    char              name[PORT_NAME_LEN];
};

int osal_mpool_create_static(osal_mpool_t *out, const char *name,
                             uint32_t block_size, uint32_t block_count, void *mem)
{
    if (out == NULL || mem == NULL || block_size == 0 || block_count == 0)
        return OSAL_E_INVAL;

    /* mem 布局：[控制块][自由链表][块区] */
    struct osal_mpool *p = (struct osal_mpool *)mem;
    memset(p, 0, sizeof(*p));
    port_name_copy(p->name, name);

    uint32_t bs = (block_size + 15u) & ~15u;        /* 16 字节对齐 */
    uint8_t *cursor = (uint8_t *)mem + ((sizeof(struct osal_mpool) + 15u) & ~15u);
    p->freelist   = (uint8_t **)cursor;
    cursor       += ((size_t)block_count * sizeof(uint8_t *) + 15u) & ~15u;
    p->base        = cursor;
    p->block_size  = bs;
    p->block_count = block_count;
    p->free_n      = block_count;

    for (uint32_t i = 0; i < block_count; i++)
        p->freelist[i] = p->base + (size_t)i * bs;

    p->sem = xSemaphoreCreateCountingStatic(block_count, block_count, &p->sb);
    if (p->sem == NULL) return OSAL_E_NOMEM;

    *out = p;
    return OSAL_OK;
}

void *osal_mpool_alloc(osal_mpool_t p, uint64_t timeout_us)
{
    if (p == NULL) return NULL;

    if (xSemaphoreTake(p->sem, us_to_ticks(timeout_us)) != pdTRUE) return NULL;

    /* 计数已拿到，链表弹出必须原子 */
    taskENTER_CRITICAL();
    void *blk = p->freelist[--p->free_n];
    taskEXIT_CRITICAL();
    return blk;
}

int osal_mpool_free(osal_mpool_t p, void *blk)
{
    if (p == NULL || blk == NULL) return OSAL_E_INVAL;

    uint8_t *b = (uint8_t *)blk;
    if (b < p->base || b >= p->base + (size_t)p->block_count * p->block_size)
        return OSAL_E_INVAL;

    taskENTER_CRITICAL();
    p->freelist[p->free_n++] = b;
    taskEXIT_CRITICAL();

    (void)xSemaphoreGive(p->sem);
    return OSAL_OK;
}

uint32_t osal_mpool_free_count(osal_mpool_t p)
{
    if (p == NULL) return 0;
    return (uint32_t)uxSemaphoreGetCount(p->sem);
}

