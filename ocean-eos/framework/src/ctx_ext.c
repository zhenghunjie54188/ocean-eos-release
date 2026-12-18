/*
 * ctx_ext.c —— App Context 扩展：带归属订阅 / 配置读 / 能力位
 *
 * 订阅归属（E-5）：
 *   静态池 12 条，每条记录 {ctx, topic, h, arg}；同一 App 上限 8 条，
 *   超过返回 FND_E_NOMEM。App destroy 时由 app_model 回调本文件的释放钩子
 *   自动退订 —— A4「on_destroy 之后不得再有回调」的落地。
 */

#include <string.h>

#include "app.h"
#include "fnd_err.h"
#include "fnd_event.h"
#include "fnd_config.h"
#include "fnd_cap.h"

#define CTX_SUB_POOL    12u
#define CTX_SUB_PER_APP 8u

typedef struct {
    fnd_app_ctx_t      *ctx;
    fnd_event_handler_t h;
    void               *arg;
    uint16_t            topic;
    uint8_t             used;
} ctx_sub_t;

static ctx_sub_t g_subs[CTX_SUB_POOL];
static uint8_t   g_hook_set;

static void ctx_release(fnd_app_ctx_t *ctx)
{
    if (ctx == NULL) return;
    for (uint32_t i = 0; i < CTX_SUB_POOL; i++) {
        if (!g_subs[i].used || g_subs[i].ctx != ctx) continue;
        (void)fnd_event_unsubscribe((fnd_topic_t)g_subs[i].topic,
                                    g_subs[i].h, g_subs[i].arg);
        g_subs[i].used = 0;
    }
}

static void ensure_hook(void)
{
    if (g_hook_set) return;
    fnd_app_set_ctx_release_hook(ctx_release);
    g_hook_set = 1;
}

int fnd_app_ctx_subscribe(fnd_app_ctx_t *ctx, fnd_topic_t topic,
                          fnd_event_handler_t h, void *arg)
{
    if (ctx == NULL || h == NULL || topic == FND_TOPIC_NONE) return FND_E_INVAL;
    ensure_hook();
    (void)fnd_event_init();

    uint32_t mine = 0;
    int free_slot = -1;
    for (uint32_t i = 0; i < CTX_SUB_POOL; i++) {
        if (!g_subs[i].used) {
            if (free_slot < 0) free_slot = (int)i;
            continue;
        }
        if (g_subs[i].ctx == ctx) {
            mine++;
            if (g_subs[i].topic == (uint16_t)topic &&
                g_subs[i].h == h && g_subs[i].arg == arg)
                return FND_E_STATE;          /* 同一 App 重复订阅 */
        }
    }
    if (mine >= CTX_SUB_PER_APP) return FND_E_NOMEM;   /* E-5：每 App 8 条上限 */
    if (free_slot < 0) return FND_E_NOMEM;             /* 全局池满 */

    int rc = fnd_event_subscribe(topic, h, arg);
    if (rc != FND_OK) return rc;

    g_subs[free_slot].ctx   = ctx;
    g_subs[free_slot].h     = h;
    g_subs[free_slot].arg   = arg;
    g_subs[free_slot].topic = (uint16_t)topic;
    g_subs[free_slot].used  = 1;
    return FND_OK;
}

int fnd_app_ctx_unsubscribe(fnd_app_ctx_t *ctx, fnd_topic_t topic,
                            fnd_event_handler_t h, void *arg)
{
    if (ctx == NULL || h == NULL) return FND_E_INVAL;
    for (uint32_t i = 0; i < CTX_SUB_POOL; i++) {
        if (!g_subs[i].used || g_subs[i].ctx != ctx) continue;
        if (g_subs[i].topic != (uint16_t)topic || g_subs[i].h != h ||
            g_subs[i].arg != arg)
            continue;
        g_subs[i].used = 0;
        return fnd_event_unsubscribe(topic, h, arg);
    }
    return FND_E_NOOPS;
}

int fnd_app_ctx_publish(fnd_app_ctx_t *ctx, fnd_topic_t topic,
                        const void *data, size_t len)
{
    if (ctx == NULL || topic == FND_TOPIC_NONE) return FND_E_INVAL;
    return fnd_event_publish(topic, data, len, 0u);
}

int fnd_app_ctx_config_str(fnd_app_ctx_t *ctx, const char *key,
                           char *out, size_t cap)
{
    if (ctx == NULL || key == NULL || out == NULL || cap == 0u) return FND_E_INVAL;
    return fnd_config_get_str(key, out, cap, "");
}

uint32_t fnd_app_ctx_caps(fnd_app_ctx_t *ctx)
{
    if (ctx == NULL) return 0u;
    return fnd_cap_mask();
}
