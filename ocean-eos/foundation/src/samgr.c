/*
 * samgr.c —— 服务管理器实现（注册 / 生命周期 / 编排 / 状态订阅）
 *
 * 零动态分配：静态表 32 槽 + 计数信号量做"等待就绪"。
 * 锁用 osal_crit（临界区极短：几次整数比较）。
 *
 * 查找/等待一族（get / get_by_name / wait / wait_by_name / find_by_cap /
 * state / count / capacity）在 samgr_lookup.c —— V0.8 按职责拆分，
 * 防止本文件顶 500 行上限（check_all 1l 守线）。
 *
 * 状态变化通知在**临界区之外**发出 —— on_start 与回调都可能调 KAL，
 * 在临界区里调用会破坏 ARM_CM4F 的 uxCriticalNesting 语义（V0.6 踩过）。
 * V0.8（D-6）：单订阅者改为订阅表（SAMGR_STATE_SUBS=4），CLI + svc 可同时订阅。
 */

#include <string.h>

#include "samgr_internal.h"
#include "kal.h"

sa_slot_t g_sas[SAMGR_MAX];
uint32_t  g_count;
static samgr_state_cb_t g_subs[SAMGR_STATE_SUBS];
static uint8_t          g_sub_n;

/* 等待用计数信号量：每次进入 READY 就 post 一次 */
static osal_sem_t g_sem;
static uint8_t    g_sem_mem[OSAL_SEM_MEM_BYTES];
static uint8_t    g_sem_inited;

/* ─────────────────────────── 内部工具 ─────────────────────────── */

static int str_eq(const char *a, const char *b)
{
    return (a != NULL && b != NULL && strcmp(a, b) == 0);
}

sa_slot_t *samgr__find_by_id(samgr_id_t id)
{
    for (uint32_t i = 0; i < g_count; i++) {
        if (g_sas[i].used && g_sas[i].desc.id == id) return &g_sas[i];
    }
    return NULL;
}

sa_slot_t *samgr__find_by_name(const char *name, const char *iface_type)
{
    for (uint32_t i = 0; i < g_count; i++) {
        if (!g_sas[i].used) continue;
        if (!str_eq(g_sas[i].desc.name, name)) continue;
        if (iface_type == NULL || str_eq(g_sas[i].desc.iface_type, iface_type))
            return &g_sas[i];
    }
    return NULL;
}

int samgr__ensure_sem(void)
{
    if (g_sem_inited) return FND_OK;

    osal_crit_key_t k = osal_crit_enter();
    if (!g_sem_inited) {
        if (osal_sem_create_static(&g_sem, "samgr", 0, SAMGR_MAX, g_sem_mem) != OSAL_OK) {
            osal_crit_exit(k);
            return FND_E_STATE;
        }
        g_sem_inited = 1;
    }
    osal_crit_exit(k);
    return FND_OK;
}

int samgr__sem_wait(uint64_t timeout_us)
{
    return (g_sem_inited) ? osal_sem_wait(g_sem, timeout_us) : OSAL_E_STATE;
}

void samgr__sem_post(void)
{
    if (g_sem_inited) (void)osal_sem_post(g_sem);
}

/* 临界区内改状态，返回是否需要通知 */
static int set_state_locked(sa_slot_t *s, samgr_state_t to, samgr_state_t *from_out)
{
    samgr_state_t from = s->state;
    if (from == to) return 0;
    s->state = to;
    if (from_out != NULL) *from_out = from;
    return 1;
}

/* 临界区外发通知（先拷一份订阅表再调，避免回调里改表） */
static void notify(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    samgr_state_cb_t cbs[SAMGR_STATE_SUBS];
    uint8_t n = 0;

    osal_crit_key_t k = osal_crit_enter();
    n = g_sub_n;
    for (uint8_t i = 0; i < n; i++) cbs[i] = g_subs[i];
    osal_crit_exit(k);

    for (uint8_t i = 0; i < n; i++)
        if (cbs[i] != NULL) cbs[i](id, from, to);
}

/* ─────────────────────────── 注册与发现 ─────────────────────────── */

int samgr_register(const samgr_sa_desc_t *d)
{
    if (d == NULL || d->name == NULL || d->iface == NULL)
        return FND_E_INVAL;

    if (samgr__ensure_sem() != FND_OK) return FND_E_STATE;

    osal_crit_key_t k = osal_crit_enter();

    if (d->id != 0 && samgr__find_by_id(d->id) != NULL) {
        osal_crit_exit(k);
        return FND_E_STATE;          /* ID 撞号 */
    }
    if (samgr__find_by_name(d->name, d->iface_type) != NULL) {
        osal_crit_exit(k);
        return FND_E_STATE;
    }
    if (g_count >= SAMGR_MAX) {
        osal_crit_exit(k);
        return FND_E_NOMEM;
    }

    sa_slot_t *s = &g_sas[g_count];
    memset(s, 0, sizeof(*s));
    s->desc = *d;
    if (s->desc.id == 0) s->desc.id = (samgr_id_t)(0xF000u + g_count);
    s->used  = 1;
    s->state = SAMGR_REGISTERED;
    g_count++;

    osal_crit_exit(k);
    return FND_OK;
}

int samgr_register_ready(const samgr_sa_desc_t *d)
{
    int rc = samgr_register(d);
    if (rc != FND_OK) return rc;

    samgr_state_t from = SAMGR_REGISTERED;
    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_name(d->name, d->iface_type);
    if (s == NULL) {
        osal_crit_exit(k);
        return FND_E_STATE;
    }
    samgr_id_t id = s->desc.id;
    (void)set_state_locked(s, SAMGR_READY, &from);
    osal_crit_exit(k);

    samgr__sem_post();
    notify(id, from, SAMGR_READY);
    return FND_OK;
}

/* ─────────────────────────── 生命周期 ─────────────────────────── */

/* 递归启动依赖。depth 防环：依赖成环是配置错误，不该在这里死循环。 */
static int start_with_deps(samgr_id_t id, uint8_t depth)
{
    if (depth > 8) return FND_E_STATE;

    samgr_sa_desc_t copy;
    samgr_state_t   st;

    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    if (s == NULL) {
        osal_crit_exit(k);
        return FND_E_INVAL;
    }
    st = s->state;
    if (st == SAMGR_READY || st == SAMGR_BUSY || st == SAMGR_STARTING) {
        osal_crit_exit(k);
        return FND_OK;
    }
    copy = s->desc;
    (void)set_state_locked(s, SAMGR_STARTING, NULL);
    osal_crit_exit(k);

    if (copy.deps != NULL) {
        for (uint32_t i = 0; copy.deps[i] != 0u; i++) {
            int rc = start_with_deps(copy.deps[i], (uint8_t)(depth + 1u));
            if (rc != FND_OK) {
                k = osal_crit_enter();
                s = samgr__find_by_id(id);
                if (s != NULL) (void)set_state_locked(s, SAMGR_FAULT, NULL);
                osal_crit_exit(k);
                notify(id, SAMGR_STARTING, SAMGR_FAULT);
                return rc;
            }
        }
    }

    int rc = FND_OK;
    if (copy.ops != NULL && copy.ops->on_start != NULL)
        rc = copy.ops->on_start(copy.ops->ctx);

    samgr_state_t from = SAMGR_STARTING;
    samgr_state_t to = (rc == FND_OK) ? SAMGR_READY : SAMGR_FAULT;

    k = osal_crit_enter();
    s = samgr__find_by_id(id);
    if (s != NULL) (void)set_state_locked(s, to, &from);
    osal_crit_exit(k);

    if (to == SAMGR_READY) samgr__sem_post();
    notify(id, from, to);
    return rc;
}

int samgr_start(samgr_id_t id)
{
    return start_with_deps(id, 0);
}

int samgr_stop(samgr_id_t id)
{
    samgr_ops_t ops;
    int have_ops;
    samgr_state_t from = SAMGR_NONE;

    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    if (s == NULL) {
        osal_crit_exit(k);
        return FND_E_INVAL;
    }
    if (s->state == SAMGR_STOPPED) {
        osal_crit_exit(k);
        return FND_OK;
    }
    if ((s->desc.flags & SA_F_AUTO) != 0u) {
        osal_crit_exit(k);
        return FND_E_STATE;
    }
    if (s->desc.ops == NULL || s->desc.ops->on_start == NULL) {
        osal_crit_exit(k);
        return FND_E_STATE;
    }
    have_ops = (s->desc.ops != NULL) ? 1 : 0;
    ops = have_ops ? *s->desc.ops : (samgr_ops_t){ 0, 0, 0 };
    (void)set_state_locked(s, SAMGR_STOPPED, &from);
    osal_crit_exit(k);

    if (have_ops && ops.on_stop != NULL) (void)ops.on_stop(ops.ctx);
    notify(id, from, SAMGR_STOPPED);
    return FND_OK;
}

int samgr_restart(samgr_id_t id)
{
    uint32_t now = (uint32_t)(osal_time_us() / 1000ull);
    int over_limit = 0;

    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    if (s == NULL) {
        osal_crit_exit(k);
        return FND_E_INVAL;
    }

    if (s->restart_cnt == 0u || (now - s->restart_ms) > SAMGR_RESTART_WINDOW_MS) {
        s->restart_ms  = now;
        s->restart_cnt = 1u;
    } else {
        s->restart_cnt++;
        if (s->restart_cnt > SAMGR_RESTART_MAX) over_limit = 1;
    }
    if (over_limit) (void)set_state_locked(s, SAMGR_FAULT, NULL);
    osal_crit_exit(k);

    if (over_limit) return FND_E_STATE;
    return start_with_deps(id, 0);
}

int samgr_run_stage(uint8_t stage)
{
    int worst = FND_OK;
    samgr_id_t ids[SAMGR_MAX];
    uint32_t n = 0;

    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < g_count && n < SAMGR_MAX; i++) {
        if (!g_sas[i].used) continue;
        if (g_sas[i].desc.stage != stage) continue;
        if ((g_sas[i].desc.flags & SA_F_AUTO) == 0u) continue;
        ids[n++] = g_sas[i].desc.id;
    }
    osal_crit_exit(k);

    for (uint32_t i = 0; i < n; i++) {
        int rc = start_with_deps(ids[i], 0);
        if (rc != FND_OK && worst == FND_OK) worst = rc;
    }
    return worst;
}

/* ─────────────────────────── 元信息 / 订阅 ─────────────────────────── */

uint32_t samgr_caps(samgr_id_t id)
{
    uint32_t caps = 0u;
    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    if (s != NULL) caps = s->desc.caps;
    osal_crit_exit(k);
    return caps;
}

const char *samgr_iface_type(samgr_id_t id)
{
    const char *t = NULL;
    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_id(id);
    if (s != NULL) t = s->desc.iface_type;
    osal_crit_exit(k);
    return t;
}

samgr_id_t samgr_id_by_name(const char *name, const char *iface_type)
{
    if (name == NULL) return 0;
    osal_crit_key_t k = osal_crit_enter();
    sa_slot_t *s = samgr__find_by_name(name, iface_type);
    samgr_id_t id = (s != NULL) ? s->desc.id : 0;
    osal_crit_exit(k);
    return id;
}

int samgr_subscribe_state(samgr_state_cb_t cb)
{
    if (cb == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    for (uint8_t i = 0; i < g_sub_n; i++) {
        if (g_subs[i] == cb) {
            osal_crit_exit(k);
            return FND_OK;              /* 幂等 */
        }
    }
    if (g_sub_n >= SAMGR_STATE_SUBS) {
        osal_crit_exit(k);
        return FND_E_FULL;
    }
    g_subs[g_sub_n++] = cb;
    osal_crit_exit(k);
    return FND_OK;
}

void samgr_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_sas, 0, sizeof(g_sas));
    g_count = 0;
    memset(g_subs, 0, sizeof(g_subs));
    g_sub_n = 0;
    osal_crit_exit(k);
}
