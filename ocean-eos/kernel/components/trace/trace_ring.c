/*
 * trace_ring.c —— 2 KB 事件环实现
 *
 * 无锁？不。用 osal_crit_enter/exit 保护：环只有 128 条，临界区是几条赋值，
 * 比无锁环的"索引回绕 + 内存序"便宜，也更难写错 —— 这里不是性能热点。
 */

#include <string.h>

#include "kal.h"
#include "trace.h"

static eos_trace_rec_t g_ring[EOS_TRACE_CAPACITY];
static uint32_t        g_head;      /* 下一条写入位置 */
static uint32_t        g_written;   /* 累计写入条数 */

void eos_trace_init(void)
{
    osal_crit_key_t k = osal_crit_enter();
    (void)memset(g_ring, 0, sizeof(g_ring));
    g_head = 0u;
    g_written = 0u;
    osal_crit_exit(k);
}

void eos_trace_put(uint16_t id, uint32_t a, uint32_t b, uint32_t c)
{
    osal_crit_key_t k = osal_crit_enter();
    eos_trace_rec_t *r = &g_ring[g_head & (EOS_TRACE_CAPACITY - 1u)];
    r->id = id;
    r->flags = 0u;
    r->a = a;
    r->b = b;
    r->c = c;
    g_head++;
    g_written++;
    osal_crit_exit(k);
}

uint32_t eos_trace_written(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_written;
    osal_crit_exit(k);
    return n;
}

uint32_t eos_trace_available(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = (g_written < EOS_TRACE_CAPACITY) ? g_written : EOS_TRACE_CAPACITY;
    osal_crit_exit(k);
    return n;
}

int eos_trace_read(uint32_t idx_from_oldest, eos_trace_rec_t *out)
{
    /* 查询型接口：未命中返回 0，不返回错误码 —— 调用方通常是从 0 开始遍历，
       "没有更多了"是正常终止条件，不是异常。 */
    if (out == NULL) return 0;

    osal_crit_key_t k = osal_crit_enter();
    uint32_t avail = (g_written < EOS_TRACE_CAPACITY) ? g_written : EOS_TRACE_CAPACITY;
    if (idx_from_oldest >= avail) {
        osal_crit_exit(k);
        return 0;
    }
    /* 最旧一条的下标 = head - avail；加 EOS_TRACE_CAPACITY 防无符号下溢 */
    uint32_t oldest = (g_head + EOS_TRACE_CAPACITY - avail) & (EOS_TRACE_CAPACITY - 1u);
    *out = g_ring[(oldest + idx_from_oldest) & (EOS_TRACE_CAPACITY - 1u)];
    osal_crit_exit(k);
    return 1;
}
