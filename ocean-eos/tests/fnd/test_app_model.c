/*
 * test_app_model.c —— 应用编程模型（V0.6 / W7，D-V6-08）
 *
 * 验证 fnd_app.h 的框架语义：登记、重名拒绝、按优先级 start、create 失败
 * 不影响其余应用、stop/destroy 收尾、get/put 的角色解析防御。
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "fnd_app.h"
#include "fnd_err.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); }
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

/* ── 记录启动顺序与生命周期 ── */

static char g_order[16];
static int  g_order_n;
static int  g_create_calls;         /* 只累计 create 调用次数，用于精准定位"哪个 app 的 create 失败" */
static int  g_fail_create_named;    /* 置 1 让第 2 次 create 返回失败 */

static int fake_create(fnd_app_ctx_t *ctx)
{
    (void)ctx;
    g_create_calls++;                        /* create 与 start 都递增 g_order_n，不能拿它定位 */
    g_order[g_order_n++] = 'c';
    return (g_fail_create_named && g_create_calls == 2) ? FND_E_STATE : FND_OK;
}

static int fake_start(fnd_app_ctx_t *ctx)
{
    (void)ctx;
    g_order[g_order_n++] = 's';
    return FND_OK;
}

static void fake_stop(fnd_app_ctx_t *ctx)  { (void)ctx; g_order[g_order_n++] = 't'; }
static void fake_destroy(fnd_app_ctx_t *ctx) { (void)ctx; g_order[g_order_n++] = 'd'; }

static const fnd_app_ops_t g_ops = {
    .on_create = fake_create, .on_start = fake_start,
    .on_stop = fake_stop, .on_destroy = fake_destroy,
};

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_register_and_count(void)
{
    t_begin("T1 登记 / 重名拒绝 / 计数 / 复位");

    fnd_app_reset();
    CHECK(fnd_app_count() == 0u, "复位后应为 0");

    const fnd_app_desc_t a = { .name = "app.a", .ops = &g_ops, .priority = 1 };
    CHECK(fnd_app_register(&a) == FND_OK, "登记失败");
    CHECK(fnd_app_count() == 1u, "计数应为 1");

    CHECK(fnd_app_register(&a) == FND_E_STATE, "重名未拒绝");
    CHECK(fnd_app_register(NULL) == FND_E_INVAL, "空描述符未拒绝");

    fnd_app_reset();
    CHECK(fnd_app_count() == 0u, "复位后应回到 0");

    t_pass();
}

static void test_start_priority_order(void)
{
    t_begin("T2 按优先级 start");

    fnd_app_reset();
    memset(g_order, 0, sizeof(g_order));
    g_order_n = 0;

    const fnd_app_desc_t lo = { .name = "app.lo", .ops = &g_ops, .priority = 1 };
    const fnd_app_desc_t hi = { .name = "app.hi", .ops = &g_ops, .priority = 9 };
    const fnd_app_desc_t mid = { .name = "app.mid", .ops = &g_ops, .priority = 5 };

    CHECK(fnd_app_register(&lo) == FND_OK, "lo 登记失败");
    CHECK(fnd_app_register(&hi) == FND_OK, "hi 登记失败");
    CHECK(fnd_app_register(&mid) == FND_OK, "mid 登记失败");

    CHECK(fnd_app_start_all() == FND_OK, "start_all 失败");
    /* 每个应用 create+start 两拍；优先级 hi(9) > mid(5) > lo(1) */
    CHECK(memcmp(g_order, "cscscs", 6) == 0, "启动顺序错：%s", g_order);

    fnd_app_stop_all();
    fnd_app_destroy_all();
    t_pass();
}

static void test_create_failure_isolation(void)
{
    t_begin("T3 create 失败不影响其余");

    fnd_app_reset();
    memset(g_order, 0, sizeof(g_order));
    g_order_n = 0;
    g_create_calls = 0;
    g_fail_create_named = 1;

    const fnd_app_desc_t a = { .name = "app.a", .ops = &g_ops, .priority = 9 };
    const fnd_app_desc_t b = { .name = "app.b", .ops = &g_ops, .priority = 5 };
    const fnd_app_desc_t c = { .name = "app.c", .ops = &g_ops, .priority = 1 };

    CHECK(fnd_app_register(&a) == FND_OK, "a 登记失败");
    CHECK(fnd_app_register(&b) == FND_OK, "b 登记失败");
    CHECK(fnd_app_register(&c) == FND_OK, "c 登记失败");

    /* a 先跑通（cs），b 的 create 失败（只记 c），c 仍跑通（cs） */
    CHECK(fnd_app_start_all() == FND_E_STATE, "应返回首个失败错误码");
    CHECK(memcmp(g_order, "csccs", 5) == 0, "失败隔离顺序错：%s", g_order);

    g_fail_create_named = 0;
    fnd_app_reset();
    t_pass();
}

static void test_get_role_defensive(void)
{
    t_begin("T4 get/put 角色解析防御");

    fnd_app_reset();
    /* 无设备注册时，get 必须返回 NULL 而不是野指针（依赖方据此降级） */
    CHECK(fnd_app_get(NULL, "no.such.role") == NULL, "未注册角色却取到句柄");
    CHECK(fnd_app_put(NULL, NULL) == FND_E_INVAL, "put(NULL) 应返回 INVAL");

    t_pass();
}

int main(void)
{
    printf("=== 应用编程模型（V0.6 / W7）===\n");

    test_register_and_count();
    test_start_priority_order();
    test_create_failure_isolation();
    test_get_role_defensive();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
