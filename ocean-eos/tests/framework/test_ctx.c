/*
 * test_ctx.c —— App Context 扩展（V0.8 / V8-6）
 *
 * 覆盖：带归属订阅 + destroy 自动退订 · 显式退订 · 配置读 · 能力位 ·
 *       每 App 8 条上限 NOMEM（E-5）· 参数校验
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "kal.h"
#include "fnd_err.h"
#include "fnd_app.h"
#include "fnd_event.h"
#include "fnd_config.h"
#include "fnd_cap.h"
#include "app.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }
static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

static void wait_ms(int ms)
{
    for (int i = 0; i < ms; i++) (void)osal_thread_sleep_us(1000, NULL);
}

static volatile int g_hits;
static fnd_app_ctx_t *g_ctx;

static void on_evt(fnd_topic_t t, const void *d, size_t len, void *arg)
{
    (void)t; (void)d; (void)len; (void)arg;
    g_hits++;
}

static int ctx_stub_create(fnd_app_ctx_t *ctx)
{
    g_ctx = ctx;
    return FND_OK;
}
static int ctx_stub_start(fnd_app_ctx_t *ctx) { (void)ctx; return FND_OK; }
static void ctx_stub_stop(fnd_app_ctx_t *ctx) { (void)ctx; }
static void ctx_stub_destroy(fnd_app_ctx_t *ctx) { (void)ctx; }

/* 名字避开 kal_caps.h 的 app_start(void)：后者是 KAL 启动钩子，同名会冲突 */
static const fnd_app_ops_t g_ops = {
    ctx_stub_create, ctx_stub_start, ctx_stub_stop, ctx_stub_destroy
};
static const fnd_app_desc_t g_desc = {
    .name = "app.ctx", .ops = &g_ops, .priority = 5,
};

static int start_app(void)
{
    fnd_app_reset();
    fnd_event_reset();
    g_ctx = NULL;
    g_hits = 0;
    if (fnd_app_register(&g_desc) != FND_OK) return -1;
    if (fnd_app_start_all() != FND_OK) return -2;
    return (g_ctx != NULL) ? 0 : -3;
}

static void test_subscribe_and_autorelease(void)
{
    t_begin("C1 订阅带归属 + destroy 自动退订");

    CHECK(start_app() == 0, "启动测试 App 失败");
    uint32_t before = fnd_event_subscriber_count();

    CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_SYS_HEARTBEAT, on_evt, g_ctx) == FND_OK,
          "ctx 订阅失败");
    CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_SYS_HEARTBEAT, on_evt, g_ctx) == FND_E_STATE,
          "重复订阅应 E_STATE");
    CHECK(fnd_event_subscriber_count() == before + 1u, "事件订阅数应 +1");

    CHECK(fnd_app_ctx_publish(g_ctx, FND_TOPIC_SYS_HEARTBEAT, NULL, 0) == FND_OK,
          "ctx publish 失败");
    for (int i = 0; i < 300 && g_hits == 0; i++) wait_ms(1);
    CHECK(g_hits >= 1, "发布后未收到事件（hits=%d）", g_hits);

    /* destroy → 自动退订 */
    fnd_app_destroy_all();
    CHECK(fnd_event_subscriber_count() == before, "destroy 后订阅未自动退订（%u != %u）",
          (unsigned)fnd_event_subscriber_count(), (unsigned)before);

    int seen = g_hits;
    CHECK(fnd_event_publish(FND_TOPIC_SYS_HEARTBEAT, NULL, 0, 0) == FND_OK, "发布失败");
    wait_ms(30);
    CHECK(g_hits == seen, "destroy 后仍收到回调（A4 违反）");

    /* 参数防御 */
    CHECK(fnd_app_ctx_subscribe(NULL, FND_TOPIC_SYS_HEARTBEAT, on_evt, NULL) == FND_E_INVAL,
          "ctx NULL 应 INVAL");
    CHECK(fnd_app_ctx_publish(NULL, FND_TOPIC_SYS_HEARTBEAT, NULL, 0) == FND_E_INVAL,
          "publish ctx NULL 应 INVAL");

    t_pass();
}

static void test_unsubscribe_explicit(void)
{
    t_begin("C2 显式退订");

    CHECK(start_app() == 0, "启动测试 App 失败");
    CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_TEMP_ALARM, on_evt, NULL) == FND_OK,
          "订阅失败");
    CHECK(fnd_app_ctx_unsubscribe(g_ctx, FND_TOPIC_TEMP_ALARM, on_evt, NULL) == FND_OK,
          "退订失败");
    CHECK(fnd_app_ctx_unsubscribe(g_ctx, FND_TOPIC_TEMP_ALARM, on_evt, NULL) == FND_E_NOOPS,
          "重复退订应 NOOPS");
    CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_TEMP_ALARM, on_evt, NULL) == FND_OK,
          "退订后应可重新订阅");

    fnd_app_destroy_all();
    CHECK(fnd_event_subscriber_count() == 0u, "destroy 后应清空");
    t_pass();
}

static void test_config_and_caps(void)
{
    t_begin("C3 配置读 / 能力位");

    CHECK(start_app() == 0, "启动测试 App 失败");
    fnd_config_reset();
    CHECK(fnd_config_set_str("app.mode", "fast") == FND_OK, "设置配置失败");
    CHECK(fnd_config_default_str("app.def", "v0") == FND_OK, "注册默认值失败");

    char buf[16] = {0};
    CHECK(fnd_app_ctx_config_str(g_ctx, "app.mode", buf, sizeof(buf)) == FND_OK,
          "ctx 读配置失败");
    CHECK(strcmp(buf, "fast") == 0, "配置值不对：%s", buf);
    CHECK(fnd_app_ctx_config_str(g_ctx, "app.def", buf, sizeof(buf)) == FND_OK,
          "ctx 读默认值失败");
    CHECK(strcmp(buf, "v0") == 0, "默认值不对：%s", buf);
    CHECK(fnd_app_ctx_config_str(NULL, "app.mode", buf, sizeof(buf)) == FND_E_INVAL,
          "ctx NULL 应 INVAL");
    CHECK(fnd_app_ctx_config_str(g_ctx, NULL, buf, sizeof(buf)) == FND_E_INVAL,
          "key NULL 应 INVAL");
    CHECK(fnd_app_ctx_config_str(g_ctx, "app.mode", NULL, 4) == FND_E_INVAL,
          "out NULL 应 INVAL");
    CHECK(fnd_app_ctx_config_str(g_ctx, "app.mode", buf, 0) == FND_E_INVAL,
          "cap 0 应 INVAL");

    uint32_t m = fnd_app_ctx_caps(g_ctx);
    CHECK(m == fnd_cap_mask(), "ctx caps 应与 fnd_cap_mask 一致（%08X != %08X）",
          (unsigned)m, (unsigned)fnd_cap_mask());
    CHECK(m != 0u, "能力位不应为 0");
    CHECK(fnd_app_ctx_caps(NULL) == 0u, "ctx NULL 应返回 0");

    fnd_app_destroy_all();
    fnd_config_reset();
    t_pass();
}

static void test_per_app_limit(void)
{
    t_begin("C4 每 App 8 条硬上限（E-5）");

    CHECK(start_app() == 0, "启动测试 App 失败");
    for (uint32_t i = 0; i < 8u; i++) {
        CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_SYS_TICK, on_evt,
                                    (void *)(uintptr_t)(i + 1u)) == FND_OK,
              "第 %u 条订阅失败", (unsigned)i);
    }
    CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_SYS_TICK, on_evt,
                                (void *)(uintptr_t)99u) == FND_E_NOMEM,
          "第 9 条应返回 FND_E_NOMEM");

    /* destroy 后退订并释放容量 */
    fnd_app_destroy_all();
    CHECK(fnd_event_subscriber_count() == 0u, "destroy 后订阅数应归零");
    CHECK(start_app() == 0, "重启 App 失败");
    CHECK(fnd_app_ctx_subscribe(g_ctx, FND_TOPIC_SYS_TICK, on_evt, NULL) == FND_OK,
          "释放后应可再订阅");
    fnd_app_destroy_all();

    t_pass();
}

int main(void)
{
    printf("=== App Context 扩展（V0.8）===\n");

    test_subscribe_and_autorelease();
    test_unsubscribe_explicit();
    test_config_and_caps();
    test_per_app_limit();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
