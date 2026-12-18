/*
 * test_want.c —— 意图（want）：同步点名 + 异步队列（V0.8 / V8-4 / V8-21）
 *
 * 覆盖：注册/重复注册/注销 · 同步派发与返回值 · 无 handler NODEV ·
 *       参数透传/超限 INVAL · 嵌套限深 · want_post 拷贝与队列满 NOMEM
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "kal.h"
#include "fnd_err.h"
#include "want.h"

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

/* ───────────────────────── 同步派发 ───────────────────────── */

static int g_sync_calls;
static int g_sync_ret = FND_OK;
static uint32_t g_sync_val;
static uint16_t g_sync_len;

static int on_sync(const want_t *w, void *ctx)
{
    int *tag = (int *)ctx;
    g_sync_calls++;
    if (tag != NULL) g_sync_val = (uint32_t)(*tag);
    g_sync_len = w->param_len;
    if (w->param_len >= sizeof(uint32_t)) {
        uint32_t v = 0;
        memcpy(&v, w->param, sizeof(v));
        g_sync_val = v;
    }
    return g_sync_ret;
}

static void test_sync(void)
{
    t_begin("W1 注册 / 重复注册 / 同步派发 / 返回值");

    want_reset();
    CHECK(want_count() == 0u, "复位后路由数应为 0");
    CHECK(want_register(NULL, on_sync, NULL) == FND_E_INVAL, "NULL action 应 INVAL");
    CHECK(want_register("a.b", NULL, NULL) == FND_E_INVAL, "NULL handler 应 INVAL");

    int tag = 7;
    CHECK(want_register("test.ping", on_sync, &tag) == FND_OK, "注册失败");
    CHECK(want_count() == 1u, "路由数应为 1");
    CHECK(want_register("test.ping", on_sync, &tag) == FND_E_STATE, "重复注册应 E_STATE");

    uint32_t payload = 0x12345678u;
    want_t w = { .action = "test.ping", .param = &payload, .param_len = sizeof(payload) };
    CHECK(want_send(&w) == FND_OK, "send 应返回 handler 返回值 OK");
    CHECK(g_sync_calls == 1, "handler 未被调用");
    CHECK(g_sync_val == 0x12345678u, "参数未透传（%08X）", (unsigned)g_sync_val);
    CHECK(g_sync_len == sizeof(payload), "param_len 不对");

    g_sync_ret = FND_E_BUSY;
    CHECK(want_send(&w) == FND_E_BUSY, "handler 返回值未上抛");
    g_sync_ret = FND_OK;

    want_t none = { .action = "no.such.action" };
    CHECK(want_send(&none) == FND_E_NODEV, "无 handler 应返回 NODEV");
    CHECK(want_send(NULL) == FND_E_INVAL, "NULL w 应 INVAL");
    CHECK(want_send(&(want_t){ .action = NULL }) == FND_E_INVAL, "action NULL 应 INVAL");

    CHECK(want_unregister("test.ping", on_sync) == FND_OK, "注销失败");
    CHECK(want_unregister("test.ping", on_sync) == FND_E_NOOPS, "重复注销应 NOOPS");
    CHECK(want_count() == 0u, "注销后路由数应为 0");
    CHECK(want_send(&w) == FND_E_NODEV, "注销后应 NODEV");

    t_pass();
}

/* ───────────────────────── 参数校验 + 递归限深 ───────────────────────── */

static int g_depth_b_rc;
static int g_depth_c_calls;

static int on_depth_c(const want_t *w, void *ctx) { (void)w; (void)ctx; g_depth_c_calls++; return FND_OK; }
static int on_depth_b(const want_t *w, void *ctx)
{
    (void)w; (void)ctx;
    want_t c = { .action = "depth.c" };
    g_depth_b_rc = want_send(&c);
    return FND_OK;
}
static int on_depth_a(const want_t *w, void *ctx)
{
    (void)w; (void)ctx;
    want_t b = { .action = "depth.b" };
    return want_send(&b);
}

static void test_recursion_and_limits(void)
{
    t_begin("W2 嵌套限深 / 参数超限");

    want_reset();
    g_depth_b_rc = 999;
    g_depth_c_calls = 0;

    CHECK(want_register("depth.a", on_depth_a, NULL) == FND_OK, "注册失败");
    CHECK(want_register("depth.b", on_depth_b, NULL) == FND_OK, "注册失败");
    CHECK(want_register("depth.c", on_depth_c, NULL) == FND_OK, "注册失败");

    want_t a = { .action = "depth.a" };
    CHECK(want_send(&a) == FND_OK, "顶层 send 应 OK");
    CHECK(g_depth_b_rc == FND_E_STATE, "第 3 层应返回 E_STATE（限深 2），实得 %d", g_depth_b_rc);
    CHECK(g_depth_c_calls == 0, "超深 handler 不应被调用");

    uint8_t big[FRAMEWORK_WANT_PARAM_MAX + 1];
    memset(big, 0, sizeof(big));
    want_t over = { .action = "depth.a", .param = big, .param_len = sizeof(big) };
    CHECK(want_send(&over) == FND_E_INVAL, "send 参数超限应 INVAL");
    CHECK(want_post(&over) == FND_E_INVAL, "post 参数超限应 INVAL");

    want_t nullp = { .action = "depth.a", .param = NULL, .param_len = 4 };
    CHECK(want_send(&nullp) == FND_E_INVAL, "param NULL 且 len>0 应 INVAL");
    CHECK(want_post(&nullp) == FND_E_INVAL, "post param NULL 应 INVAL");

    t_pass();
}

/* ───────────────────────── 异步队列 ───────────────────────── */

static volatile int g_gate;
static volatile int g_in_handler;
static int g_ac_calls;
static uint8_t g_ac_param[FRAMEWORK_WANT_PARAM_MAX];
static uint16_t g_ac_len;
static char g_ac_action[FRAMEWORK_WANT_ACTION_MAX];
static volatile int g_ac_ok;

static int on_async(const want_t *w, void *ctx)
{
    (void)ctx;
    g_in_handler = 1;
    while (!g_gate) (void)osal_thread_sleep_us(1000, NULL);

    g_ac_calls++;
    g_ac_len = w->param_len;
    if (w->param_len > 0u) memcpy(g_ac_param, w->param, w->param_len);
    memcpy(g_ac_action, w->action, sizeof(g_ac_action));
    g_ac_ok = 1;
    return FND_OK;
}

static void test_post(void)
{
    t_begin("W3 want_post：拷贝参数 / 异步执行");

    want_reset();
    g_gate = 0;
    g_in_handler = 0;
    g_ac_calls = 0;
    g_ac_ok = 0;
    memset(g_ac_param, 0, sizeof(g_ac_param));

    CHECK(want_register("test.async", on_async, NULL) == FND_OK, "注册失败");

    uint8_t buf[4] = { 0x11, 0x22, 0x33, 0x44 };
    char action[FRAMEWORK_WANT_ACTION_MAX];
    memcpy(action, "test.async", 11);
    want_t w = { .action = action, .param = buf, .param_len = sizeof(buf) };

    CHECK(want_post(&w) == FND_OK, "post 入队失败");

    /* 等 worker 进入 handler（此时它已持有拷贝快照） */
    for (int i = 0; i < 500 && !g_in_handler; i++) wait_ms(1);
    CHECK(g_in_handler != 0, "worker 未在 500ms 内执行");

    /* 调用方立刻改写原始缓冲区与 action 字符串：handler 看到的必须是拷贝 */
    memset(buf, 0xEE, sizeof(buf));
    memset(action, 'X', sizeof(action));
    g_gate = 1;

    for (int i = 0; i < 500 && !g_ac_ok; i++) wait_ms(1);
    CHECK(g_ac_ok != 0, "handler 未完成");
    CHECK(g_ac_len == 4u, "param_len 不对：%u", (unsigned)g_ac_len);
    CHECK(g_ac_param[0] == 0x11 && g_ac_param[1] == 0x22 &&
          g_ac_param[2] == 0x33 && g_ac_param[3] == 0x44, "参数不是入队时的拷贝");
    CHECK(strcmp(g_ac_action, "test.async") == 0, "action 不是入队时的拷贝");

    want_t none = { .action = "no.route" };
    CHECK(want_post(&none) == FND_E_NODEV, "post 无路由应 NODEV");

    t_pass();
}

static void test_queue_full(void)
{
    t_begin("W4 want_post：队列满返回 NOMEM（不阻塞）");

    want_reset();
    g_gate = 0;
    g_in_handler = 0;
    g_ac_calls = 0;
    g_ac_ok = 0;

    CHECK(want_register("test.full", on_async, NULL) == FND_OK, "注册失败");

    want_t w = { .action = "test.full" };
    CHECK(want_post(&w) == FND_OK, "首条 post 失败");
    for (int i = 0; i < 500 && !g_in_handler; i++) wait_ms(1);
    CHECK(g_in_handler != 0, "worker 未启动");

    /* worker 被 handler 卡住，队列容量 FRAMEWORK_WANT_Q 条都会被填满 */
    int accepted = 0;
    for (unsigned i = 0; i < FRAMEWORK_WANT_Q; i++) {
        if (want_post(&w) == FND_OK) accepted++;
        else break;
    }
    CHECK(accepted == (int)FRAMEWORK_WANT_Q, "队列容量应为 %u，接受 %d",
          (unsigned)FRAMEWORK_WANT_Q, accepted);
    CHECK(want_post(&w) == FND_E_NOMEM, "队列满应返回 FND_E_NOMEM");

    g_gate = 1;
    for (int i = 0; i < 500 && g_ac_calls < (int)FRAMEWORK_WANT_Q; i++) wait_ms(1);
    t_pass();
}

int main(void)
{
    printf("=== want 意图（V0.8）===\n");

    test_sync();
    test_recursion_and_limits();
    test_post();
    test_queue_full();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
