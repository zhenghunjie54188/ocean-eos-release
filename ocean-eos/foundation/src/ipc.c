/*
 * ipc.c —— 通信子系统实现
 *
 * ipc-local 是 samgr_get 的语义收口；ipc-msg 只负责"把消息交给传输层"，
 * 不含队列、不含重传、不含应答超时 —— 那些属于 dist 子系统。
 *
 * 这样切的好处：裁掉 dist 时，ipc 仍在且不空转（Transport 未注入即返回 E_STATE）。
 */

#include <string.h>

#include "ipc.h"
#include "kal.h"        /* 临界区：只在实现里要，接口头不再把 osal 泄给上层 */

static ipc_send_fn g_send_fn;
static uint16_t    g_seq = 1u;      /* 0 保留为"无序号" */

void *ipc_lookup(samgr_id_t id)
{
    return samgr_get(id);
}

int ipc_ready(samgr_id_t id, uint64_t timeout_us)
{
    return samgr_wait(id, timeout_us);
}

int ipc_set_transport(ipc_send_fn fn)
{
    osal_crit_key_t k = osal_crit_enter();
    g_send_fn = fn;
    osal_crit_exit(k);
    return FND_OK;
}

int ipc_transport_ready(void)
{
    osal_crit_key_t k = osal_crit_enter();
    int ready = (g_send_fn != NULL) ? 1 : 0;
    osal_crit_exit(k);
    return ready;
}

int ipc_send(const ipc_msg_t *m)
{
    if (m == NULL) return FND_E_INVAL;
    if (m->hdr.len > IPC_PAYLOAD_MAX) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    ipc_send_fn fn = g_send_fn;
    osal_crit_exit(k);

    if (fn == NULL) return FND_E_STATE;   /* 没有链路：明确失败，不假装成功 */
    return fn(m);
}

void ipc_msg_init(ipc_msg_t *m, samgr_id_t src, samgr_id_t dst,
                  uint16_t op, uint16_t seq, const void *payload, uint16_t len)
{
    if (m == NULL) return;

    memset(m, 0, sizeof(*m));
    m->hdr.src = src;
    m->hdr.dst = dst;
    m->hdr.op  = op;
    m->hdr.seq = seq;
    m->hdr.len = (len > IPC_PAYLOAD_MAX) ? (uint16_t)IPC_PAYLOAD_MAX : len;

    if (payload != NULL && m->hdr.len > 0u)
        memcpy(m->payload, payload, m->hdr.len);
}

uint16_t ipc_seq_alloc(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint16_t s = g_seq++;
    if (g_seq == 0u) g_seq = 1u;
    osal_crit_exit(k);
    return s;
}
