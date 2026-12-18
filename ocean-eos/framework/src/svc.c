/*
 * svc.c —— 服务对接层（框架对下的唯一入口）
 *
 * 流程：SAMGR 查找 → iface_type 校验 → caps 校验 → 句柄缓存。
 * 缓存失效（E-1）：
 *   ① 命中时校验 samgr_state 仍为 READY/BUSY（防偷换）
 *   ② 首次使用时订阅 samgr 状态变化，任一状态变化清掉对应 id 的缓存项
 * 语义（E-2）：need_caps == 0 不校验；非 0 必须是服务 desc.caps 的子集。
 */

#include <string.h>

#include "svc.h"
#include "fnd_err.h"
#include "kal.h"

typedef struct {
    const void *iface;
    const char *iface_type;
    uint32_t    caps;
    uint16_t    id;
    uint8_t     used;
} svc_entry_t;

static svc_entry_t g_cache[SVC_MAX];
static uint8_t     g_subscribed;

static int state_ready(samgr_state_t st)
{
    return (st == SAMGR_READY || st == SAMGR_BUSY) ? 1 : 0;
}

static void svc_on_state(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)from;
    (void)to;
    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < SVC_MAX; i++) {
        if (g_cache[i].used && g_cache[i].id == id) g_cache[i].used = 0;
    }
    osal_crit_exit(k);
}

static void svc_ensure_sub(void)
{
    if (g_subscribed) return;
    if (samgr_subscribe_state(svc_on_state) == FND_OK) g_subscribed = 1;
}

int svc_get(samgr_id_t id, const char *iface, uint32_t need_caps, const void **out)
{
    if (id == 0 || iface == NULL || out == NULL) return FND_E_INVAL;
    *out = NULL;

    svc_ensure_sub();

    /* 缓存命中：先核对 iface_type、状态与 caps */
    {
        int hit = 0;
        const void *cached = NULL;
        uint32_t caps = 0;
        int matched_iface = 0;

        osal_crit_key_t k = osal_crit_enter();
        for (uint32_t i = 0; i < SVC_MAX; i++) {
            if (!g_cache[i].used || g_cache[i].id != id) continue;
            hit           = 1;
            matched_iface = (g_cache[i].iface_type != NULL &&
                             strcmp(g_cache[i].iface_type, iface) == 0) ? 1 : 0;
            cached        = g_cache[i].iface;
            caps          = g_cache[i].caps;
            if (!matched_iface) g_cache[i].used = 0;   /* 换了 iface 要求：旧项无效 */
            break;
        }
        osal_crit_exit(k);

        if (hit) {
            if (!matched_iface) return FND_E_NOOPS;
            samgr_state_t st = samgr_state(id);
            if (!state_ready(st)) {
                osal_crit_key_t k2 = osal_crit_enter();
                for (uint32_t i = 0; i < SVC_MAX; i++)
                    if (g_cache[i].used && g_cache[i].id == id) g_cache[i].used = 0;
                osal_crit_exit(k2);
            } else {
                if (need_caps != 0u && (caps & need_caps) != need_caps) return FND_E_PERM;
                *out = cached;
                return FND_OK;
            }
        }
    }

    /* 未命中：查 SAMGR（可能触发懒启动） */
    const void *p = samgr_get(id);
    if (p == NULL) return FND_E_NODEV;
    if (!state_ready(samgr_state(id))) return FND_E_NODEV;

    const char *it = samgr_iface_type(id);
    if (it == NULL || strcmp(it, iface) != 0) return FND_E_NOOPS;

    uint32_t caps = samgr_caps(id);
    if (need_caps != 0u && (caps & need_caps) != need_caps) return FND_E_PERM;

    osal_crit_key_t k = osal_crit_enter();
    int slot = -1;
    for (uint32_t i = 0; i < SVC_MAX; i++) {
        if (g_cache[i].used && g_cache[i].id == id) { slot = (int)i; break; }
    }
    if (slot < 0) {
        for (uint32_t i = 0; i < SVC_MAX; i++) {
            if (!g_cache[i].used) { slot = (int)i; break; }
        }
    }
    if (slot < 0) {
        osal_crit_exit(k);
        return FND_E_NOMEM;                 /* 缓存满：明确失败，不偷偷不缓存 */
    }
    g_cache[slot].iface      = p;
    g_cache[slot].iface_type = it;
    g_cache[slot].caps       = caps;
    g_cache[slot].id         = (uint16_t)id;
    g_cache[slot].used       = 1;
    osal_crit_exit(k);

    *out = p;
    return FND_OK;
}

int svc_get_by_name(const char *name, const char *iface, uint32_t need_caps,
                    const void **out)
{
    if (name == NULL || iface == NULL || out == NULL) return FND_E_INVAL;
    *out = NULL;

    samgr_id_t id = samgr_id_by_name(name, NULL);
    if (id == 0) return FND_E_NODEV;
    return svc_get(id, iface, need_caps, out);
}

int svc_put(samgr_id_t id)
{
    if (id == 0) return FND_E_INVAL;
    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < SVC_MAX; i++) {
        if (g_cache[i].used && g_cache[i].id == id) {
            g_cache[i].used = 0;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_NOOPS;
}

uint32_t svc_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = 0;
    for (uint32_t i = 0; i < SVC_MAX; i++)
        if (g_cache[i].used) n++;
    osal_crit_exit(k);
    return n;
}

void svc_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_cache, 0, sizeof(g_cache));
    osal_crit_exit(k);
    g_subscribed = 0;
}
