/*
 * kal_ipc.c —— posix 端口的「IPC」实现（queue / memory pool）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 消息队列 ─────────────────────────── */

struct osal_queue {
    pthread_mutex_t m;
    pthread_cond_t  not_empty;
    pthread_cond_t  not_full;
    uint8_t        *buf;
    uint32_t        item_size;
    uint32_t        depth;
    uint32_t        head;
    uint32_t        count;
    char            name[NAME_LEN];
};

int osal_queue_create_static(osal_queue_t *out, const char *name,
                             uint32_t item_size, uint32_t depth, void *mem)
{
    if (out == NULL || mem == NULL || item_size == 0 || depth == 0) return OSAL_E_INVAL;

    /* mem 布局：[控制块][缓冲区]，由调用者按 OSAL_QUEUE_MEM_SIZE 申请 */
    struct osal_queue *q = (struct osal_queue *)mem;
    memset(q, 0, sizeof(*q));
    PORT_NAME_COPY(q->name, name);
    q->item_size = item_size;
    q->depth     = depth;
    q->buf       = (uint8_t *)mem + ((sizeof(struct osal_queue) + 15u) & ~15u);

    if (pthread_mutex_init(&q->m, NULL) != 0) return OSAL_E_STATE;
    if (cond_init_mono(&q->not_empty) != OSAL_OK) { pthread_mutex_destroy(&q->m); return OSAL_E_STATE; }
    if (cond_init_mono(&q->not_full) != OSAL_OK) {
        pthread_cond_destroy(&q->not_empty); pthread_mutex_destroy(&q->m); return OSAL_E_STATE;
    }

    *out = q;
    return OSAL_OK;
}

static int queue_put_common(osal_queue_t q, const void *item, uint64_t timeout_us)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;

    pthread_mutex_lock(&q->m);
    struct timespec ts;
    if (timeout_us != OSAL_WAIT_FOREVER) abs_mono(timeout_us, &ts);

    while (q->count == q->depth) {
        if (timeout_us == 0) { pthread_mutex_unlock(&q->m); return OSAL_E_BUSY; }
        if (timeout_us == OSAL_WAIT_FOREVER) {
            pthread_cond_wait(&q->not_full, &q->m);
        } else {
            int rc = pthread_cond_timedwait(&q->not_full, &q->m, &ts);
            if (rc == ETIMEDOUT) { pthread_mutex_unlock(&q->m); return OSAL_E_TIMEOUT; }
        }
    }

    uint32_t idx = (q->head + q->count) % q->depth;
    memcpy(q->buf + (size_t)idx * q->item_size, item, q->item_size);
    q->count++;
    pthread_cond_signal(&q->not_empty);
    pthread_mutex_unlock(&q->m);
    return OSAL_OK;
}

int osal_queue_put(osal_queue_t q, const void *item, uint64_t timeout_us)
{
    if (osal_in_isr()) return OSAL_E_PERM;
    return queue_put_common(q, item, timeout_us);
}

int osal_queue_put_from_isr(osal_queue_t q, const void *item)
{
    /* ISR 内禁止阻塞：满则立即返回 BUSY（对应 FreeRTOS 的 K_NO_WAIT） */
    return queue_put_common(q, item, 0);
}

int osal_queue_get(osal_queue_t q, void *item, uint64_t timeout_us)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    if (osal_in_isr()) return OSAL_E_PERM;

    pthread_mutex_lock(&q->m);
    struct timespec ts;
    if (timeout_us != OSAL_WAIT_FOREVER) abs_mono(timeout_us, &ts);

    while (q->count == 0) {
        if (timeout_us == 0) { pthread_mutex_unlock(&q->m); return OSAL_E_TIMEOUT; }
        if (timeout_us == OSAL_WAIT_FOREVER) {
            pthread_cond_wait(&q->not_empty, &q->m);
        } else {
            int rc = pthread_cond_timedwait(&q->not_empty, &q->m, &ts);
            if (rc == ETIMEDOUT) { pthread_mutex_unlock(&q->m); return OSAL_E_TIMEOUT; }
        }
    }

    memcpy(item, q->buf + (size_t)q->head * q->item_size, q->item_size);
    q->head = (q->head + 1u) % q->depth;
    q->count--;
    pthread_cond_signal(&q->not_full);
    pthread_mutex_unlock(&q->m);
    return OSAL_OK;
}

int osal_queue_peek(osal_queue_t q, void *item)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    pthread_mutex_lock(&q->m);
    if (q->count == 0) { pthread_mutex_unlock(&q->m); return OSAL_E_TIMEOUT; }
    memcpy(item, q->buf + (size_t)q->head * q->item_size, q->item_size);
    pthread_mutex_unlock(&q->m);
    return OSAL_OK;
}

uint32_t osal_queue_count(osal_queue_t q)
{
    if (q == NULL) return 0;
    pthread_mutex_lock(&q->m);
    uint32_t n = q->count;
    pthread_mutex_unlock(&q->m);
    return n;
}

int osal_queue_reset(osal_queue_t q)
{
    if (q == NULL) return OSAL_E_INVAL;
    pthread_mutex_lock(&q->m);
    q->head = q->count = 0;
    pthread_cond_broadcast(&q->not_full);
    pthread_mutex_unlock(&q->m);
    return OSAL_OK;
}

/* ─────────────────────────── 固定块内存池 ─────────────────────────── */

struct osal_mpool {
    pthread_mutex_t  m;
    pthread_cond_t   c;
    uint8_t         *base;
    uint32_t         block_size;     /* 已对齐 */
    uint32_t         block_count;
    uint32_t         free_count;
    uint8_t        **free_list;
    char             name[NAME_LEN];
};

int osal_mpool_create_static(osal_mpool_t *out, const char *name,
                             uint32_t block_size, uint32_t block_count, void *mem)
{
    if (out == NULL || mem == NULL || block_size == 0 || block_count == 0) return OSAL_E_INVAL;

    /* mem 布局：[控制块][空闲链表][块区] */
    struct osal_mpool *p = (struct osal_mpool *)mem;
    memset(p, 0, sizeof(*p));
    PORT_NAME_COPY(p->name, name);

    uint32_t bs = (block_size + 15u) & ~15u;     /* 16 字节对齐 */
    uint8_t *cursor = (uint8_t *)mem + ((sizeof(struct osal_mpool) + 15u) & ~15u);
    p->free_list   = (uint8_t **)cursor;
    cursor        += ((size_t)block_count * sizeof(uint8_t *) + 15u) & ~15u;
    p->base        = cursor;
    p->block_size  = bs;
    p->block_count = block_count;
    p->free_count  = block_count;

    for (uint32_t i = 0; i < block_count; i++)
        p->free_list[i] = p->base + (size_t)i * bs;

    if (pthread_mutex_init(&p->m, NULL) != 0) return OSAL_E_STATE;
    if (cond_init_mono(&p->c) != OSAL_OK) { pthread_mutex_destroy(&p->m); return OSAL_E_STATE; }

    *out = p;
    return OSAL_OK;
}

void *osal_mpool_alloc(osal_mpool_t p, uint64_t timeout_us)
{
    if (p == NULL) return NULL;

    pthread_mutex_lock(&p->m);
    struct timespec ts;
    if (timeout_us != OSAL_WAIT_FOREVER) abs_mono(timeout_us, &ts);

    while (p->free_count == 0) {
        if (timeout_us == 0) { pthread_mutex_unlock(&p->m); return NULL; }
        if (timeout_us == OSAL_WAIT_FOREVER) {
            pthread_cond_wait(&p->c, &p->m);
        } else {
            if (pthread_cond_timedwait(&p->c, &p->m, &ts) == ETIMEDOUT) {
                pthread_mutex_unlock(&p->m);
                return NULL;
            }
        }
    }

    void *blk = p->free_list[--p->free_count];
    pthread_mutex_unlock(&p->m);
    return blk;
}

int osal_mpool_free(osal_mpool_t p, void *blk)
{
    if (p == NULL || blk == NULL) return OSAL_E_INVAL;

    uint8_t *b = (uint8_t *)blk;
    if (b < p->base || b >= p->base + (size_t)p->block_count * p->block_size)
        return OSAL_E_INVAL;

    pthread_mutex_lock(&p->m);
    p->free_list[p->free_count++] = b;
    pthread_cond_signal(&p->c);
    pthread_mutex_unlock(&p->m);
    return OSAL_OK;
}

uint32_t osal_mpool_free_count(osal_mpool_t p)
{
    if (p == NULL) return 0;
    pthread_mutex_lock(&p->m);
    uint32_t n = p->free_count;
    pthread_mutex_unlock(&p->m);
    return n;
}

