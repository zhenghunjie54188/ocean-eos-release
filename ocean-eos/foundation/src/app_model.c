/*
 * app_model.c —— 应用编程模型（V0.6 / W7，V0.8 扩展编排状态）
 *
 * 实现 fnd_app.h：描述符登记表 + 按优先级 create/start + 角色依赖注入。
 *
 * 设计约束：
 *   1. 静态表、零 malloc（与 HDF 注册表同口径：容量满了返回 FND_E_NOMEM）
 *   2. start_all 里 create 失败**不影响其余应用**：一个应用起不来不该拖垮整机
 *   3. fnd_app_get 直接委托 fnd_devmgr_get_role：角色解析仍由设备管理器统一负责
 *
 * V0.8：补状态机（STARTED / DEGRADED / FAILED / STOPPED）、requires 角色检查、
 * 单 App 启停/销毁/枚举（launcher 的编排原语），以及 ctx 释放钩子（自动退订）。
 * 状态真值只在本文件一处，framework/launcher.c 只做排序与聚合。
 */

#include <stddef.h>
#include <string.h>

#include "eos_subsys.h"

#include "fnd_app.h"
#include "fnd_cap.h"
#if EOS_SUB_HARDWARE
#include "fnd_devmgr.h"
#endif

#define FND_APP_MAX 16

struct fnd_app_ctx {
    const fnd_app_desc_t *desc;
};

typedef struct {
    const fnd_app_desc_t *desc;
    struct fnd_app_ctx     ctx;
    uint8_t                created;
    uint8_t                started;
    uint8_t                state;        /* fnd_app_state_t */
    int32_t                last_err;
} fnd_app_slot_t;

static fnd_app_slot_t        g_apps[FND_APP_MAX];
static fnd_app_ctx_release_fn g_release_hook;

static fnd_app_slot_t *find_slot(const char *name)
{
    if (name == NULL) return NULL;
    for (uint32_t i = 0; i < FND_APP_MAX; i++) {
        if (g_apps[i].desc != NULL && strcmp(g_apps[i].desc->name, name) == 0)
            return &g_apps[i];
    }
    return NULL;
}

static void eval_requires(const fnd_app_desc_t *desc, uint8_t *total, uint8_t *ok)
{
    uint8_t t = 0, o = 0;
    if (desc->requires != NULL) {
        for (const char *const *r = desc->requires; *r != NULL; r++) {
            t++;
            if (fnd_cap_has_role(*r)) o++;
        }
    }
    *total = t;
    *ok    = o;
}

static int start_slot(fnd_app_slot_t *s)
{
    if (s->started) return FND_OK;

    uint8_t total = 0, ok = 0;
    eval_requires(s->desc, &total, &ok);

    if (s->desc->ops->on_create != NULL) {
        int rc = s->desc->ops->on_create(&s->ctx);
        if (rc != FND_OK) {
            s->state    = (uint8_t)FND_APP_FAILED;
            s->last_err = (int32_t)rc;
            return rc;
        }
    }
    s->created = 1;

    if (s->desc->ops->on_start != NULL) {
        int rc = s->desc->ops->on_start(&s->ctx);
        if (rc != FND_OK) {
            s->state    = (uint8_t)FND_APP_FAILED;
            s->last_err = (int32_t)rc;
            return rc;
        }
    }
    s->started  = 1;
    s->last_err = 0;
    s->state    = (ok == total) ? (uint8_t)FND_APP_STARTED : (uint8_t)FND_APP_DEGRADED;
    return FND_OK;
}

int fnd_app_register(const fnd_app_desc_t *desc)
{
    if (desc == NULL || desc->name == NULL || desc->ops == NULL) return FND_E_INVAL;

    for (uint32_t i = 0; i < FND_APP_MAX; i++) {
        if (g_apps[i].desc != NULL && strcmp(g_apps[i].desc->name, desc->name) == 0)
            return FND_E_STATE;                       /* 重名必须拒 */
    }
    for (uint32_t i = 0; i < FND_APP_MAX; i++) {
        if (g_apps[i].desc == NULL) {
            memset(&g_apps[i], 0, sizeof(g_apps[i]));
            g_apps[i].desc      = desc;
            g_apps[i].ctx.desc  = desc;
            g_apps[i].state     = (uint8_t)FND_APP_IDLE;
            return FND_OK;
        }
    }
    return FND_E_NOMEM;
}

int fnd_app_start_all(void)
{
    /* 按优先级降序排列下标（数值大先 start），但**不动 g_apps 本体** ——
       created/started 标志必须留在 g_apps 里。 */
    uint32_t idx[FND_APP_MAX];
    uint32_t n = 0;
    for (uint32_t i = 0; i < FND_APP_MAX; i++)
        if (g_apps[i].desc != NULL) idx[n++] = i;

    for (uint32_t a = 1; a < n; a++) {
        uint32_t key = idx[a];
        int32_t  j = (int32_t)a - 1;
        while (j >= 0 && g_apps[idx[j]].desc->priority < g_apps[key].desc->priority) {
            idx[j + 1] = idx[j];
            j--;
        }
        idx[j + 1] = key;
    }

    int first_err = FND_OK;
    for (uint32_t k = 0; k < n; k++) {
        fnd_app_slot_t *s = &g_apps[idx[k]];
        if (s->started) continue;                     /* 幂等：已起的跳过 */
        int rc = start_slot(s);
        if (rc != FND_OK && first_err == FND_OK) first_err = rc;
    }
    return first_err;
}

int fnd_app_start_one(const char *name)
{
    if (name == NULL) return FND_E_INVAL;
    fnd_app_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NOOPS;
    return start_slot(s);
}

int fnd_app_stop_one(const char *name)
{
    if (name == NULL) return FND_E_INVAL;
    fnd_app_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NOOPS;

    if (s->started) {
        if (s->desc->ops->on_stop != NULL) s->desc->ops->on_stop(&s->ctx);
        s->started = 0;
        s->state   = (uint8_t)FND_APP_STOPPED;
    } else if (s->state == (uint8_t)FND_APP_FAILED) {
        s->state = (uint8_t)FND_APP_STOPPED;
    }
    return FND_OK;
}

int fnd_app_destroy_one(const char *name)
{
    if (name == NULL) return FND_E_INVAL;
    fnd_app_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NOOPS;

    if (s->created && s->desc->ops->on_destroy != NULL)
        s->desc->ops->on_destroy(&s->ctx);
    if (g_release_hook != NULL) g_release_hook(&s->ctx);
    s->created = 0;
    s->started = 0;
    s->state   = (uint8_t)FND_APP_IDLE;
    return FND_OK;
}

void fnd_app_stop_all(void)
{
    for (uint32_t i = 0; i < FND_APP_MAX; i++) {
        fnd_app_slot_t *s = &g_apps[i];
        if (s->desc == NULL || !s->started) continue;
        if (s->desc->ops->on_stop != NULL) s->desc->ops->on_stop(&s->ctx);
        s->started = 0;
        s->state   = (uint8_t)FND_APP_STOPPED;
    }
}

void fnd_app_destroy_all(void)
{
    for (uint32_t i = 0; i < FND_APP_MAX; i++) {
        fnd_app_slot_t *s = &g_apps[i];
        if (s->desc == NULL) continue;
        if (s->created && s->desc->ops->on_destroy != NULL)
            s->desc->ops->on_destroy(&s->ctx);
        if (g_release_hook != NULL) g_release_hook(&s->ctx);
        s->created = 0;
        s->started = 0;
        s->state   = (uint8_t)FND_APP_IDLE;
    }
}

fnd_dev_t fnd_app_get(fnd_app_ctx_t *ctx, const char *role)
{
    (void)ctx;
#if EOS_SUB_HARDWARE
    return fnd_devmgr_get_role(role);
#else
    /* 裁掉 hardware 集：没有设备管理器就按角色取不到句柄。 */
    (void)role;
    return (fnd_dev_t)0;
#endif
}

int fnd_app_put(fnd_app_ctx_t *ctx, fnd_dev_t dev)
{
    (void)ctx;
#if EOS_SUB_HARDWARE
    return fnd_devmgr_put(dev);
#else
    (void)dev;
    return FND_E_NODEV;
#endif
}

int fnd_app_state(const char *name, fnd_app_state_t *out)
{
    if (name == NULL || out == NULL) return FND_E_INVAL;
    fnd_app_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NOOPS;
    *out = (fnd_app_state_t)s->state;
    return FND_OK;
}

int fnd_app_info_at(uint32_t idx, fnd_app_info_t *out)
{
    if (out == NULL) return FND_E_INVAL;

    uint32_t k = 0;
    for (uint32_t i = 0; i < FND_APP_MAX; i++) {
        fnd_app_slot_t *s = &g_apps[i];
        if (s->desc == NULL) continue;
        if (k == idx) {
            uint8_t total = 0, ok = 0;
            eval_requires(s->desc, &total, &ok);
            out->name           = s->desc->name;
            out->state          = (fnd_app_state_t)s->state;
            out->priority       = s->desc->priority;
            out->requires_total = total;
            out->requires_ok    = ok;
            out->last_err       = s->last_err;
            return FND_OK;
        }
        k++;
    }
    return FND_E_NOOPS;
}

void fnd_app_set_ctx_release_hook(fnd_app_ctx_release_fn fn)
{
    g_release_hook = fn;
}

uint32_t fnd_app_count(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < FND_APP_MAX; i++)
        if (g_apps[i].desc != NULL) n++;
    return n;
}

void fnd_app_reset(void)
{
    memset(g_apps, 0, sizeof(g_apps));
}
