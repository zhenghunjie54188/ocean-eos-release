/*
 * samgr_lookup.c —— 服务查找与等待（从 samgr.c 按职责切出，V0.8）
 *
 * 包含：samgr_get / samgr_get_by_name / samgr_wait / samgr_wait_by_name /
 *       samgr_find_by_cap / samgr_state / samgr_count / samgr_capacity
 * 共享槽位表与信号量经 samgr_internal.h 访问（同一 core-base 集内）。
 */

#include <stddef.h>

#include "samgr_internal.h"
#include "kal.h"

#define SAMGR_WAIT_POLL_US 10000u

void *samgr_get(samgr_id_t id)
{
    int need_start = 0;

    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    if (s != NULL && (s->state == SAMGR_READY || s->state == SAMGR_BUSY)) {
        const void *iface = s->desc.iface;
        osal_crit_exit(k);
        return (void *)iface;
    }
    if (s != NULL && (s->state == SAMGR_REGISTERED || s->state == SAMGR_STOPPED) &&
        (s->desc.flags & SA_F_AUTO) == 0u &&
        s->desc.ops != NULL && s->desc.ops->on_start != NULL) {
        need_start = 1;                 /* ONDEMAND 懒启动（含 STOPPED 后可再拉起） */
    }
    osal_crit_exit(k);

    if (need_start) {
        (void)samgr_start(id);
        k = osal_crit_enter();
        s = samgr__find_by_id(id);
        void *p = NULL;
        if (s != NULL && (s->state == SAMGR_READY || s->state == SAMGR_BUSY))
            p = (void *)s->desc.iface;
        osal_crit_exit(k);
        return p;
    }
    return NULL;
}

const void *samgr_get_by_name(const char *name, const char *iface_type)
{
    if (name == NULL) return NULL;

    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_name(name, iface_type);
    const void *p = NULL;
    if (s != NULL && (s->state == SAMGR_READY || s->state == SAMGR_BUSY))
        p = s->desc.iface;
    osal_crit_exit(k);
    return p;
}

static int is_ready(samgr_id_t id)
{
    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    int ready = (s != NULL && (s->state == SAMGR_READY || s->state == SAMGR_BUSY)) ? 1 : 0;
    osal_crit_exit(k);
    return ready;
}

int samgr_wait(samgr_id_t id, uint64_t timeout_us)
{
    if (id == 0) return FND_E_INVAL;
    if (samgr__ensure_sem() != FND_OK) return FND_E_STATE;

    uint64_t deadline = 0;
    if (timeout_us != OSAL_WAIT_FOREVER)
        deadline = osal_time_us() + timeout_us;

    for (;;) {
        if (is_ready(id)) return FND_OK;
        if (timeout_us == 0) return FND_E_TIMEOUT;

        uint64_t wait_us = SAMGR_WAIT_POLL_US;
        if (timeout_us != OSAL_WAIT_FOREVER) {
            uint64_t now = osal_time_us();
            if (now >= deadline) return FND_E_TIMEOUT;
            wait_us = deadline - now;
            if (wait_us > SAMGR_WAIT_POLL_US) wait_us = SAMGR_WAIT_POLL_US;
        }
        (void)samgr__sem_wait(wait_us);
    }
}

int samgr_wait_by_name(const char *name, const char *iface_type, uint64_t timeout_us)
{
    if (name == NULL) return FND_E_INVAL;
    if (samgr__ensure_sem() != FND_OK) return FND_E_STATE;

    uint64_t deadline = 0;
    if (timeout_us != OSAL_WAIT_FOREVER)
        deadline = osal_time_us() + timeout_us;

    for (;;) {
        if (samgr_get_by_name(name, iface_type) != NULL) return FND_OK;
        if (timeout_us == 0) return FND_E_TIMEOUT;

        uint64_t wait_us = SAMGR_WAIT_POLL_US;
        if (timeout_us != OSAL_WAIT_FOREVER) {
            uint64_t now = osal_time_us();
            if (now >= deadline) return FND_E_TIMEOUT;
            wait_us = deadline - now;
            if (wait_us > SAMGR_WAIT_POLL_US) wait_us = SAMGR_WAIT_POLL_US;
        }
        (void)samgr__sem_wait(wait_us);
    }
}

samgr_id_t samgr_find_by_cap(uint32_t caps)
{
    samgr_id_t found = 0;

    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < g_count; i++) {
        if (!g_sas[i].used) continue;
        if (g_sas[i].state != SAMGR_READY && g_sas[i].state != SAMGR_BUSY) continue;
        if ((g_sas[i].desc.caps & caps) != caps) continue;
        found = g_sas[i].desc.id;
        break;
    }
    osal_crit_exit(k);
    return found;
}

samgr_state_t samgr_state(samgr_id_t id)
{
    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    samgr_state_t st = (s != NULL) ? s->state : SAMGR_NONE;
    osal_crit_exit(k);
    return st;
}

uint32_t samgr_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_count;
    osal_crit_exit(k);
    return n;
}

uint32_t samgr_capacity(void) { return SAMGR_MAX; }
