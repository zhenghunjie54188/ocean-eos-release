/*
 * test_launcher.c —— 启动编排（V0.8 / V8-5）
 *
 * 覆盖：priority 顺序 · 失败隔离 · requires 缺失 → DEGRADED · restart ·
 *       stop 逆序 · stats / dump / state · 无 App / 全部失败返回码
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "fnd_err.h"
#include "fnd_app.h"
#include "launcher.h"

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

/* ───────────────────────── 可观测 App 桩（最多 4 个）───────────────────────── */

#define NSTUB 4

typedef struct {
    char        tag;
    int         fail_create;
    int         fail_start;
    int         creates, starts, stops, destroys;
} stub_t;

static stub_t g_stubs[NSTUB];
static char   g_order[32];
static int    g_order_n;

static void mark(char c)
{
    if (g_order_n < (int)sizeof(g_order) - 1) g_order[g_order_n++] = c;
    g_order[g_order_n] = '\0';
}

#define DEFINE_STUB_OPS(idx)                                                     \
    static int create_##idx(fnd_app_ctx_t *ctx)                                  \
    {                                                                            \
        (void)ctx;                                                               \
        g_stubs[idx].creates++;                                                  \
        mark(g_stubs[idx].tag);                                                  \
        return g_stubs[idx].fail_create ? FND_E_STATE : FND_OK;                  \
    }                                                                            \
    static int start_##idx(fnd_app_ctx_t *ctx)                                   \
    {                                                                            \
        (void)ctx;                                                               \
        g_stubs[idx].starts++;                                                   \
        mark((char)(g_stubs[idx].tag - 32));                                     \
        return g_stubs[idx].fail_start ? FND_E_STATE : FND_OK;                   \
    }                                                                            \
    static void stop_##idx(fnd_app_ctx_t *ctx)                                   \
    { (void)ctx; g_stubs[idx].stops++; mark(g_stubs[idx].tag); }                 \
    static void destroy_##idx(fnd_app_ctx_t *ctx)                                \
    { (void)ctx; g_stubs[idx].destroys++; }                                      \
    static const fnd_app_ops_t g_ops_##idx = {                                   \
        create_##idx, start_##idx, stop_##idx, destroy_##idx                     \
    };

DEFINE_STUB_OPS(0)
DEFINE_STUB_OPS(1)
DEFINE_STUB_OPS(2)
DEFINE_STUB_OPS(3)

static const fnd_app_ops_t *ops_of(int idx)
{
    switch (idx) {
    case 0: return &g_ops_0;
    case 1: return &g_ops_1;
    case 2: return &g_ops_2;
    default: return &g_ops_3;
    }
}

static fnd_app_desc_t g_desc[NSTUB];

static void reset_stubs(void)
{
    memset(g_stubs, 0, sizeof(g_stubs));
    g_order_n = 0;
    g_order[0] = '\0';
    fnd_app_reset();
}

static int add_app(int idx, const char *name, uint8_t prio, char tag,
                   const char *const *requires, int fail_create, int fail_start)
{
    g_stubs[idx].tag = tag;
    g_stubs[idx].fail_create = fail_create;
    g_stubs[idx].fail_start  = fail_start;

    memset(&g_desc[idx], 0, sizeof(g_desc[idx]));
    g_desc[idx].name     = name;
    g_desc[idx].ops      = ops_of(idx);
    g_desc[idx].requires = requires;
    g_desc[idx].priority = prio;
    return fnd_app_register(&g_desc[idx]);
}

static const char *const REQ_MISSING[] = { "no.such.role", NULL };

/* ───────────────────────── T1 priority 顺序 ───────────────────────── */

static void test_priority_order(void)
{
    t_begin("L1 按 priority 降序 create + start");

    reset_stubs();
    CHECK(add_app(0, "app.lo",  1, 'l', NULL, 0, 0) == FND_OK, "注册 lo 失败");
    CHECK(add_app(1, "app.hi",  9, 'h', NULL, 0, 0) == FND_OK, "注册 hi 失败");
    CHECK(add_app(2, "app.mid", 5, 'm', NULL, 0, 0) == FND_OK, "注册 mid 失败");

    CHECK(launcher_start_all() == FND_OK, "launcher_start_all 应返回 OK");
    /* 每个 App 先 create(tag) 再 start(大写 tag) */
    CHECK(strcmp(g_order, "hHmMlL") == 0, "启动顺序错：%s（应 hHmMlL）", g_order);

    launcher_state_t st = LAUNCHER_FAILED;
    CHECK(launcher_app_state("app.hi", &st) == FND_OK && st == LAUNCHER_RUNNING,
          "hi 应为 RUNNING");
    CHECK(launcher_app_state("app.mid", &st) == FND_OK && st == LAUNCHER_RUNNING,
          "mid 应为 RUNNING");
    CHECK(launcher_app_state("app.lo", &st) == FND_OK && st == LAUNCHER_RUNNING,
          "lo 应为 RUNNING");

    launcher_stats_t s;
    launcher_stats(&s);
    CHECK(s.total == 3 && s.launched == 3 && s.failed == 0 && s.degraded == 0,
          "stats 不对：total=%u launched=%u failed=%u degraded=%u",
          (unsigned)s.total, (unsigned)s.launched, (unsigned)s.failed, (unsigned)s.degraded);

    t_pass();
}

/* ───────────────────────── T2 失败隔离 ───────────────────────── */

static void test_failure_isolation(void)
{
    t_begin("L2 单个失败不影响其余");

    reset_stubs();
    CHECK(add_app(0, "app.badcreate", 9, 'x', NULL, 1, 0) == FND_OK, "注册失败");
    CHECK(add_app(1, "app.ok1",       5, 'a', NULL, 0, 0) == FND_OK, "注册失败");
    CHECK(add_app(2, "app.badstart",  3, 'y', NULL, 0, 1) == FND_OK, "注册失败");
    CHECK(add_app(3, "app.ok2",       1, 'c', NULL, 0, 0) == FND_OK, "注册失败");

    CHECK(launcher_start_all() == FND_OK, "至少一个成功应返回 OK（不是 STATE）");

    launcher_state_t st = LAUNCHER_STOPPED;
    CHECK(launcher_app_state("app.badcreate", &st) == FND_OK && st == LAUNCHER_FAILED,
          "create 失败应为 FAILED");
    CHECK(launcher_app_state("app.badstart", &st) == FND_OK && st == LAUNCHER_FAILED,
          "start 失败应为 FAILED");
    CHECK(launcher_app_state("app.ok1", &st) == FND_OK && st == LAUNCHER_RUNNING,
          "ok1 应继续 RUNNING");
    CHECK(launcher_app_state("app.ok2", &st) == FND_OK && st == LAUNCHER_RUNNING,
          "ok2 应继续 RUNNING");
    CHECK(g_stubs[1].starts == 1 && g_stubs[3].starts == 1, "其余 App 应完成 start");

    launcher_stats_t s;
    launcher_stats(&s);
    CHECK(s.total == 4 && s.launched == 2 && s.failed == 2,
          "stats 不对：total=%u launched=%u failed=%u",
          (unsigned)s.total, (unsigned)s.launched, (unsigned)s.failed);

    t_pass();
}

/* ───────────────────────── T3 DEGRADED ───────────────────────── */

static void test_degraded(void)
{
    t_begin("L3 requires 角色缺失 → DEGRADED（仍 create/start）");

    reset_stubs();
    CHECK(add_app(0, "app.deg", 5, 'd', REQ_MISSING, 0, 0) == FND_OK, "注册失败");

    CHECK(launcher_start_all() == FND_OK, "降级启动仍算已拉起");
    CHECK(g_stubs[0].creates == 1 && g_stubs[0].starts == 1,
          "DEGRADED 仍应 create + start（不把 App 拖死）");

    launcher_state_t st = LAUNCHER_STOPPED;
    CHECK(launcher_app_state("app.deg", &st) == FND_OK && st == LAUNCHER_DEGRADED,
          "应为 DEGRADED，实为 %s", launcher_state_name(st));

    launcher_stats_t s;
    launcher_stats(&s);
    CHECK(s.total == 1 && s.launched == 1 && s.degraded == 1 && s.failed == 0,
          "stats 不对：launched=%u degraded=%u failed=%u",
          (unsigned)s.launched, (unsigned)s.degraded, (unsigned)s.failed);

    char buf[128];
    /* 小缓冲返回 0 且不写半截 */
    CHECK(launcher_dump(buf, 4) == 0, "cap 不足应返回 0");
    CHECK(launcher_dump(buf, sizeof(buf)) > 0, "dump 失败");
    CHECK(strstr(buf, "app.deg DEGRADED requires=0/1") != NULL,
          "dump 内容不对：%s", buf);
    /* V0.9 三性 / V9-6：首行带启动耗时与 App 数（launcher_dump 新增能力） */
    CHECK(strstr(buf, "boot_ms=") != NULL && strstr(buf, "apps=1") != NULL,
          "dump 首行应含 boot_ms= 与 apps=1：%s", buf);

    t_pass();
}

/* ───────────────────────── T4 restart ───────────────────────── */

static void test_restart(void)
{
    t_begin("L4 launcher_restart（stop → destroy → create → start）");

    reset_stubs();
    CHECK(add_app(0, "app.re", 5, 'r', NULL, 0, 0) == FND_OK, "注册失败");
    CHECK(launcher_start_all() == FND_OK, "启动失败");
    CHECK(g_stubs[0].creates == 1 && g_stubs[0].starts == 1, "初始启动计数不对");

    CHECK(launcher_restart("app.re") == FND_OK, "restart 失败");
    CHECK(g_stubs[0].stops == 1 && g_stubs[0].destroys == 1,
          "restart 应先 stop + destroy（stops=%d destroys=%d）",
          g_stubs[0].stops, g_stubs[0].destroys);
    CHECK(g_stubs[0].creates == 2 && g_stubs[0].starts == 2,
          "restart 应重新 create + start（creates=%d starts=%d）",
          g_stubs[0].creates, g_stubs[0].starts);

    launcher_state_t st = LAUNCHER_STOPPED;
    CHECK(launcher_app_state("app.re", &st) == FND_OK && st == LAUNCHER_RUNNING,
          "restart 后应 RUNNING");
    CHECK(launcher_restart("no.such.app") == FND_E_NOOPS, "未登记应 NOOPS");

    t_pass();
}

/* ───────────────────────── T5 stop 逆序 ───────────────────────── */

static void test_stop_reverse(void)
{
    t_begin("L5 launcher_stop_all 按启动逆序停");

    reset_stubs();
    CHECK(add_app(0, "app.l", 1, 'l', NULL, 0, 0) == FND_OK, "注册失败");
    CHECK(add_app(1, "app.m", 5, 'm', NULL, 0, 0) == FND_OK, "注册失败");
    CHECK(add_app(2, "app.h", 9, 'h', NULL, 0, 0) == FND_OK, "注册失败");
    CHECK(launcher_start_all() == FND_OK, "启动失败");

    g_order_n = 0;
    g_order[0] = '\0';
    launcher_stop_all();
    CHECK(strcmp(g_order, "lmh") == 0, "停止顺序应为 lmh（低优先级先停），实为 %s", g_order);

    launcher_state_t st = LAUNCHER_RUNNING;
    CHECK(launcher_app_state("app.h", &st) == FND_OK && st == LAUNCHER_STOPPED,
          "停后应为 STOPPED");
    launcher_stats_t s;
    launcher_stats(&s);
    CHECK(s.launched == 0, "全部停止后 launched 应为 0");

    t_pass();
}

/* ───────────────────────── T6 边界返回码 ───────────────────────── */

static void test_edge_codes(void)
{
    t_begin("L6 无 App / 全部失败 / dump 边界");

    reset_stubs();
    CHECK(launcher_start_all() == FND_E_NOMEM, "无 App 应返回 NOMEM");

    reset_stubs();
    CHECK(add_app(0, "app.onlybad", 5, 'b', NULL, 1, 0) == FND_OK, "注册失败");
    CHECK(launcher_start_all() == FND_E_STATE, "全部失败应返回 STATE");

    launcher_state_t st;
    CHECK(launcher_app_state("nope", &st) == FND_E_NOOPS, "未知 App 应 NOOPS");
    CHECK(launcher_app_state(NULL, &st) == FND_E_INVAL, "name NULL 应 INVAL");
    CHECK(launcher_app_state("app.onlybad", NULL) == FND_E_INVAL, "out NULL 应 INVAL");

    CHECK(launcher_dump(NULL, 16) == 0, "buf NULL 应返回 0");
    char buf[32];
    CHECK(launcher_dump(buf, 0) == 0, "cap 0 应返回 0");
    CHECK(strcmp(launcher_state_name(LAUNCHER_RUNNING), "RUNNING") == 0, "状态名错");
    CHECK(strcmp(launcher_state_name(LAUNCHER_DEGRADED), "DEGRADED") == 0, "状态名错");
    CHECK(strcmp(launcher_state_name(LAUNCHER_FAILED), "FAILED") == 0, "状态名错");
    CHECK(strcmp(launcher_state_name(LAUNCHER_STOPPED), "STOPPED") == 0, "状态名错");

    t_pass();
}

int main(void)
{
    printf("=== launcher 启动编排（V0.8）===\n");

    test_priority_order();
    test_failure_isolation();
    test_degraded();
    test_restart();
    test_stop_reverse();
    test_edge_codes();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
