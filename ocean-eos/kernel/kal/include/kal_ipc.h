/**
 * @file kal_ipc.h
 * @brief KAL 能力域：消息队列 / 固定块内存池 / 工作队列
 * @ingroup group_osal
 */

/*
 * kal_ipc.h —— KAL 能力域：消息队列 / 固定块内存池 / 工作队列
 *
 * 划分理由：队列与内存池是"传数据"，与线程调度无关；工作队列是"延后执行"，
 * 归在 kal_time.h（和定时器同属时间域）。三个头按 5 个能力域切，不按 OS 切。
 */

#ifndef KAL_IPC_H
#define KAL_IPC_H

#include <stddef.h>          /* NULL：不用传递包含（check_deps §5） */
#include <stdint.h>

#include "kal_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ 消息队列 ============================ */

typedef struct osal_queue *osal_queue_t;

/* item_size 建议 <= 64；超出请用 osal_mpool + 指针
 * @pre  out/name 非空；item_size>0、depth>0；mem 足够（port 内部开销见实现 _Static_assert）
 * @post 空队列，句柄写入 *out
 * @isr  禁止 */
int      osal_queue_create_static(osal_queue_t *out, const char *name,
                                  uint32_t item_size, uint32_t depth, void *mem);
/* @pre  q/item 非空；item_size 与创建时一致；非 ISR
 * @post 拷贝 item 入队（成功）；满且 timeout=0 → OSAL_E_BUSY，否则等待后 OSAL_E_TIMEOUT
 * @isr  禁止（OSAL_E_PERM） */
int      osal_queue_put(osal_queue_t q, const void *item, uint64_t timeout_us);
/* @pre  q/item 非空；@post 入队或返回 OSAL_E_BUSY（不阻塞）
 * @isr  允许 */
int      osal_queue_put_from_isr(osal_queue_t q, const void *item);
/* @pre  q/item 非空；@post 拷贝出队；空则等待，超时 OSAL_E_TIMEOUT
 * @isr  禁止 */
int      osal_queue_get(osal_queue_t q, void *item, uint64_t timeout_us);
/* @pre  q/item 非空；@post 只读不取；空返回 OSAL_E_TIMEOUT
 * @isr  禁止（部分 port 内部取锁） */
int      osal_queue_peek(osal_queue_t q, void *item);
/* @pre  q 有效；@post 返回当前条目数；@isr 只读允许 */
uint32_t osal_queue_count(osal_queue_t q);
/* @pre  q 有效且无人正在使用；@post 队列清空（丢弃全部条目）
 * @isr  禁止 */
int      osal_queue_reset(osal_queue_t q);

/* ============================ 固定块内存池 ============================ */

typedef struct osal_mpool *osal_mpool_t;

/* @pre  out/name 非空；block_size ≥ sizeof(void*) 且对齐；block_count>0；mem 足够
 * @post 全部块空闲，句柄写入 *out
 * @isr  禁止 */
int      osal_mpool_create_static(osal_mpool_t *out, const char *name,
                                  uint32_t block_size, uint32_t block_count, void *mem);
/* @pre  p 有效；非 ISR
 * @post 取一块（成功）或 NULL（空且超时）；timeout=0 立即返回 NULL
 * @isr  禁止 */
void    *osal_mpool_alloc(osal_mpool_t p, uint64_t timeout_us);
/* @pre  块来自本池且未重复归还
 * @post 归还到池；重复归还/外来块属契约违反（POSIX/FreeRTOS 表现不同）
 * @isr  禁止 */
int      osal_mpool_free(osal_mpool_t p, void *blk);
/* @pre  p 有效；@post 返回当前空闲块数；@isr 只读允许 */
uint32_t osal_mpool_free_count(osal_mpool_t p);

#ifdef __cplusplus
}
#endif

#endif /* KAL_IPC_H */
