/*
 * app_demo.c —— demo 应用走业务框架层的样板（V0.8 / V8-7）
 *
 * 这里演示"一个 App 该长什么样"：
 *   - 用 fnd_app_register 登记描述符
 *   - on_create 用 fnd_app_ctx_subscribe 订阅（带归属，destroy 自动退订）
 *   - 由 launcher_start_all 按 priority 拉起
 * 其余五个 ability 仍走 fnd_ability（V0.6），不强制迁移。
 */

#include <stddef.h>
#include <stdint.h>

#include "fnd_app.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#include "app.h"
#include "launcher.h"

#include "demo_abilities.h"

static volatile uint32_t g_fw_beats;

static void on_fw_beat(fnd_topic_t topic, const void *data, size_t len, void *arg)
{
    (void)topic; (void)data; (void)len; (void)arg;
    g_fw_beats++;
}

static int demo_app_create(fnd_app_ctx_t *ctx)
{
    return fnd_app_ctx_subscribe(ctx, FND_TOPIC_SYS_HEARTBEAT, on_fw_beat, NULL);
}

static int demo_app_start(fnd_app_ctx_t *ctx) { (void)ctx; return 0; }
static void demo_app_stop(fnd_app_ctx_t *ctx) { (void)ctx; }
static void demo_app_destroy(fnd_app_ctx_t *ctx) { (void)ctx; }

static const fnd_app_ops_t g_demo_ops = {
    .on_create = demo_app_create,
    .on_start  = demo_app_start,
    .on_stop   = demo_app_stop,
    .on_destroy = demo_app_destroy,
};

static const fnd_app_desc_t g_demo_app = {
    .name = "app.demo",
    .ops  = &g_demo_ops,
    .requires = NULL,
    .stack_bytes = 0,
    .priority = 5,
};

int demo_fw_register(void)
{
    return fnd_app_register(&g_demo_app);
}

int demo_fw_start(void)
{
    return launcher_start_all();
}

void demo_fw_stop(void)
{
    launcher_stop_all();
    fnd_app_destroy_all();
}

uint32_t demo_fw_beats(void)
{
    return g_fw_beats;
}
