/*
 * kal_ipc.c —— zephyr 端口的「IPC」实现（queue / memory pool）
 *
 * 由 V0.5 的单文件 kal_port.c 按能力域切出：一个能力域一个 TU，
 * 改同步原语不必把 800 行读完。跨域 helper 在 kal_port_priv.h。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

/* ─────────────────────────── 消息队列 ─────────────────────────── */

struct osal_queue {
    struct k_msgq mq;
    uint32_t      item_size;
    uint32_t      depth;
    char          name[NAME_LEN];
};

/*
 * mem 布局：[控制块][8 对齐填充][消息缓冲 depth*item_size]
 *
 * item_size 不限 4 的倍数：核对 v3.7.1 的 kernel/msg_q.c，k_msgq_init 与
 * put/get 只做 memcpy，没有任何对齐断言（早期版本有此约束，这里按 3.7 实际行为写）。
 */
#define ALIGN_UP(n, a)  (((n) + ((a) - 1u)) & ~((a) - 1u))

int osal_queue_create_static(osal_queue_t *out, const char *name,
                             uint32_t item_size, uint32_t depth, void *mem)
{
    if (out == NULL || mem == NULL || depth == 0u) return OSAL_E_INVAL;
    if (item_size == 0u)                           return OSAL_E_INVAL;

    /* mem 布局：[控制块][4 对齐填充][消息缓冲 depth*item_size] */
    struct osal_queue *q = (struct osal_queue *)mem;
    memset(q, 0, sizeof(*q));
    name_copy(q->name, name);
    q->item_size = item_size;
    q->depth     = depth;

    char *buf = (char *)mem + ALIGN_UP(sizeof(struct osal_queue), 8u);
    k_msgq_init(&q->mq, buf, (size_t)item_size, depth);

    *out = q;
    return OSAL_OK;
}

int osal_queue_put(osal_queue_t q, const void *item, uint64_t timeout_us)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    if (k_is_in_isr()) return OSAL_E_PERM;       /* C5：用 *_from_isr */

    int rc = k_msgq_put(&q->mq, item, us_to_timeout(timeout_us));
    if (rc == 0) return OSAL_OK;
    return (timeout_us == 0) ? OSAL_E_BUSY : OSAL_E_TIMEOUT;
}

int osal_queue_put_from_isr(osal_queue_t q, const void *item)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;

    /* ISR 内不得阻塞：满则立即 BUSY */
    return (k_msgq_put(&q->mq, item, K_NO_WAIT) == 0) ? OSAL_OK : OSAL_E_BUSY;
}

int osal_queue_get(osal_queue_t q, void *item, uint64_t timeout_us)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    if (k_is_in_isr()) return OSAL_E_PERM;

    return (k_msgq_get(&q->mq, item, us_to_timeout(timeout_us)) == 0)
           ? OSAL_OK : OSAL_E_TIMEOUT;
}

int osal_queue_peek(osal_queue_t q, void *item)
{
    if (q == NULL || item == NULL) return OSAL_E_INVAL;
    return (k_msgq_peek(&q->mq, item) == 0) ? OSAL_OK : OSAL_E_TIMEOUT;
}

uint32_t osal_queue_count(osal_queue_t q)
{
    return (q != NULL) ? k_msgq_num_used_get(&q->mq) : 0;
}

int osal_queue_reset(osal_queue_t q)
{
    if (q == NULL) return OSAL_E_INVAL;
    k_msgq_purge(&q->mq);
    return OSAL_OK;
}

/* ─────────────────────────── 固定块内存池 ─────────────────────────── */

struct osal_mpool {
    struct k_mem_slab slab;
    uint32_t          block_size;    /* 已按 8 对齐 */
    uint32_t          block_count;
    char              name[NAME_LEN];
};

int osal_mpool_create_static(osal_mpool_t *out, const char *name,
                             uint32_t block_size, uint32_t block_count, void *mem)
{
    if (out == NULL || mem == NULL || block_size == 0u || block_count == 0u)
        return OSAL_E_INVAL;

    struct osal_mpool *p = (struct osal_mpool *)mem;
    memset(p, 0, sizeof(*p));
    name_copy(p->name, name);

    /* mem_slab 要求块按指针宽度对齐；向上取到 8 对 32/64 位都成立 */
    uint32_t bs = ALIGN_UP(block_size, 8u);
    p->block_size  = bs;
    p->block_count = block_count;

    char *base = (char *)mem + ALIGN_UP(sizeof(struct osal_mpool), 8u);
    k_mem_slab_init(&p->slab, base, (size_t)bs, block_count);

    *out = p;
    return OSAL_OK;
}

void *osal_mpool_alloc(osal_mpool_t p, uint64_t timeout_us)
{
    if (p == NULL) return NULL;

    void *blk = NULL;
    if (k_mem_slab_alloc(&p->slab, &blk, us_to_timeout(timeout_us)) != 0)
        return NULL;
    return blk;
}

int osal_mpool_free(osal_mpool_t p, void *blk)
{
    if (p == NULL || blk == NULL) return OSAL_E_INVAL;
    /* v3.7.1 的 k_mem_slab_free 返回 void（不是 int），没有错误可判；
     * 传错指针由内核自身 CHECKIF/__ASSERT 兜住。 */
    k_mem_slab_free(&p->slab, blk);
    return OSAL_OK;
}

uint32_t osal_mpool_free_count(osal_mpool_t p)
{
    return (p != NULL) ? k_mem_slab_num_free_get(&p->slab) : 0;
}

