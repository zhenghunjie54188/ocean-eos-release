/*
 * test_foundation.c —— Foundation 层验证（S1b）
 *
 * 重点不是"函数能跑"，而是三条契约：
 *   1. 服务/事件只在"注册之后"可用，等待不会死等
 *   2. 生命周期按 level 顺序执行，早期失败即致命
 *   3. Ability 能反复 stop/start 而不泄漏订阅（A3）——跑 1000 次
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "kal.h"
#include "fnd_err.h"
#include "samgr.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#include "fnd_lifecycle.h"
#include "fnd_task.h"
#include "fnd_config.h"
#include "fnd_devmgr.h"
#include "fnd_ability.h"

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

/* ═════════════ F1 服务总线 ═════════════ */

static const int g_fake_net_iface = 42;

static void test_service_bus(void)
{
    t_begin("F1 服务总线");

    samgr_reset();

    CHECK(samgr_get_by_name("net", "net_iface") == NULL, "未注册就查到了服务");

    const samgr_sa_desc_t svc = {
        .name = "net", .iface_type = "net_iface", .iface = &g_fake_net_iface,
    };
    CHECK(samgr_register_ready(&svc) == FND_OK, "注册失败");
    CHECK(samgr_count() == 1, "注册后计数应为 1");

    CHECK(samgr_get_by_name("net", "net_iface") == &g_fake_net_iface, "取值不一致");
    CHECK(samgr_get_by_name("net", "other_iface") == NULL, "类型不符应返回 NULL");

    /* 双键重复必须拒绝：同名字不同接口类型允许，同名字同类型不允许 */
    CHECK(samgr_register_ready(&svc) == FND_E_STATE, "重复注册未被拒绝");
    const samgr_sa_desc_t svc2 = {
        .name = "net", .iface_type = "net_iface_v2", .iface = &g_fake_net_iface,
    };
    CHECK(samgr_register_ready(&svc2) == FND_OK, "同名字不同接口类型应允许");

    /* 等待：已存在立即返回；不存在则超时，不能死等 */
    CHECK(samgr_wait_by_name("net", "net_iface", 0) == FND_OK, "已有服务 wait 失败");

    uint64_t t0 = osal_time_us();
    CHECK(samgr_wait_by_name("nope", "nope_iface", 30000) == FND_E_TIMEOUT, "等待不存在的服务应超时");
    uint64_t dt = osal_time_us() - t0;
    CHECK(dt >= 25000 && dt <= 300000, "超时时间不符：%lu us", (unsigned long)dt);

    t_pass();
}

/* ═════════════ F2 事件总线 ═════════════ */

static volatile int g_sync_hits;
static volatile int g_async_hits;
static uint32_t      g_last_payload;

static void on_temp_sync(fnd_topic_t t, const void *d, size_t len, void *arg)
{
    (void)t; (void)arg;
    if (len == sizeof(uint32_t) && d != NULL) g_last_payload = *(const uint32_t *)d;
    g_sync_hits++;
}

static void on_temp_async(fnd_topic_t t, const void *d, size_t len, void *arg)
{
    (void)t; (void)arg;
    if (len == sizeof(uint32_t) && d != NULL) g_last_payload = *(const uint32_t *)d;
    g_async_hits++;
}

static void test_event_bus(void)
{
    t_begin("F2 事件总线");

    CHECK(fnd_event_init() == FND_OK, "事件线程启动失败");

    g_sync_hits = g_async_hits = 0;
    g_last_payload = 0;

    CHECK(fnd_event_subscribe(FND_TOPIC_TEMP_ALARM, on_temp_sync, NULL) == FND_OK, "订阅失败");
    CHECK(fnd_event_subscribe(FND_TOPIC_TEMP_ALARM, on_temp_sync, NULL) == FND_E_STATE,
          "重复订阅未被拒绝");

    /* 同步：在本线程内立刻分发 */
    uint32_t v = 61;
    CHECK(fnd_event_publish(FND_TOPIC_TEMP_ALARM, &v, sizeof(v), 1) == FND_OK, "同步发布失败");
    CHECK(g_sync_hits == 1, "同步发布未分发（hits=%d）", g_sync_hits);
    CHECK(g_last_payload == 61, "负载未正确传递（%u）", (unsigned)g_last_payload);

    /* 异步：由事件线程分发，必须等它跑完 */
    CHECK(fnd_event_subscribe(FND_TOPIC_TEMP_ALARM, on_temp_async, NULL) == FND_OK, "异步订阅失败");
    v = 77;
    CHECK(fnd_event_publish(FND_TOPIC_TEMP_ALARM, &v, sizeof(v), 0) == FND_OK, "异步发布失败");

    for (int i = 0; i < 200 && g_async_hits == 0; i++) osal_thread_sleep_us(2000, NULL);
    CHECK(g_async_hits == 1, "异步发布未在 400ms 内分发（hits=%d）", g_async_hits);

    /* 退订后不再收到 */
    CHECK(fnd_event_unsubscribe(FND_TOPIC_TEMP_ALARM, on_temp_async, NULL) == FND_OK, "退订失败");
    int before = g_async_hits;
    v = 99;
    CHECK(fnd_event_publish(FND_TOPIC_TEMP_ALARM, &v, 0, 0) == FND_OK, "发布失败");
    for (int i = 0; i < 50; i++) osal_thread_sleep_us(2000, NULL);
    CHECK(g_async_hits == before, "退订后仍收到事件");

    /* 超过单次负载上限必须拒绝，而不是截断（截断会静默传错数据） */
    uint8_t big[FND_EVENT_MAX_DATA + 1] = {0};
    CHECK(fnd_event_publish(FND_TOPIC_TEMP_ALARM, big, sizeof(big), 0) == FND_E_INVAL,
          "超长负载未被拒绝");

    CHECK(fnd_event_unsubscribe(FND_TOPIC_TEMP_ALARM, on_temp_sync, NULL) == FND_OK, "退订失败");
    t_pass();
}

/* ═════════════ F3 生命周期 ═════════════ */

static char g_order[8];
static int  g_order_n;

static int hook_a(void) { g_order[g_order_n++] = 'A'; return FND_OK; }
static int hook_b(void) { g_order[g_order_n++] = 'B'; return FND_OK; }
static int hook_c(void) { g_order[g_order_n++] = 'C'; return FND_OK; }
static int hook_fail_early(void) { return FND_E_STATE; }

static void test_lifecycle(void)
{
    t_begin("F3 生命周期顺序");

    fnd_lifecycle_reset();
    g_order_n = 0;

    /* 故意乱序注册，执行必须按 level 排好 */
    CHECK(fnd_lifecycle_register(FND_INIT_COMPONENT, hook_c, "c") == FND_OK, "注册失败");
    CHECK(fnd_lifecycle_register(FND_INIT_EARLY, hook_a, "a") == FND_OK, "注册失败");
    CHECK(fnd_lifecycle_register(FND_INIT_SERVICE, hook_b, "b") == FND_OK, "注册失败");
    CHECK(fnd_lifecycle_register(FND_INIT_MAX + 1, hook_a, "bad") == FND_E_INVAL,
          "越界 level 未被拒绝");

    CHECK(fnd_lifecycle_run_all() == FND_OK, "run_all 失败");
    CHECK(g_order_n == 3, "应执行 3 个钩子，实际 %d", g_order_n);
    CHECK(g_order[0] == 'A' && g_order[1] == 'B' && g_order[2] == 'C',
          "执行顺序错：%c%c%c（应为 ABC）", g_order[0], g_order[1], g_order[2]);

    /* 早期（<= SERVICE）失败是致命的 */
    fnd_lifecycle_reset();
    CHECK(fnd_lifecycle_register(FND_INIT_SERVICE, hook_fail_early, "bad") == FND_OK, "注册失败");
    CHECK(fnd_lifecycle_run_all() == FND_E_STATE, "早期失败应作为致命错误返回");

    fnd_lifecycle_reset();
    t_pass();
}

/* ═════════════ F4 任务服务 ═════════════ */

static osal_sem_t g_task_sem;
static uint8_t    g_task_sem_mem[256];

static void task_body(void *arg)
{
    (void)arg;
    (void)osal_sem_post(g_task_sem);
    /* C4：线程函数不得 return。两个端口现在都会对 return 报错，
     * 以前靠 native 端口的"安静退出"蒙过去。 */
    osal_thread_exit();
}

static void test_tasks(void)
{
    t_begin("F4 线程预算");

    fnd_task_reset();
    CHECK(osal_sem_create_static(&g_task_sem, "t4", 0, 4, g_task_sem_mem) == OSAL_OK,
          "sem 创建失败");

    fnd_task_cfg_t cfg = {
        .name = "worker1", .fn = task_body, .arg = NULL,
        .stack_bytes = 3072, .prio = 4, .owner = "compA",
    };
    CHECK(fnd_task_spawn(&cfg) == FND_OK, "spawn 1 失败");
    cfg.name = "worker2";
    cfg.owner = "compB";
    CHECK(fnd_task_spawn(&cfg) == FND_OK, "spawn 2 失败");

    CHECK(fnd_task_count() == 2, "任务数应为 2，实为 %u", (unsigned)fnd_task_count());
    CHECK(fnd_task_stack_total() == 6144, "栈总量应为 6144，实为 %u",
          (unsigned)fnd_task_stack_total());
    CHECK(fnd_task_stack_of_owner("compA") == 3072, "按 owner 统计不对");

    /* D-1 / V8-16：超配额请求必须被拒绝（既不多给也不悄悄截断） */
    cfg.name = "worker3";
    cfg.owner = "compC";
    cfg.stack_bytes = FND_TASK_STACK_QUOTA + 4096;
    CHECK(fnd_task_spawn(&cfg) == FND_E_INVAL, "超配额请求应返回 FND_E_INVAL");
    CHECK(fnd_task_count() == 2, "拒绝后任务数不应变化（实为 %u）", (unsigned)fnd_task_count());
    CHECK(fnd_task_stack_of_owner("compC") == 0, "被拒绝的任务不应计入栈统计");
    CHECK(fnd_task_stack_total() == 6144, "被拒绝的任务不应改变栈总量");

    /* D-12：任务统计快照与诊断 dump（native 测不到水位时 measured=0） */
    fnd_task_stat_t st;
    CHECK(fnd_task_get_stat(0, &st) == FND_OK, "get_stat(0) 失败");
    CHECK(st.name != NULL && strcmp(st.name, "worker1") == 0,
          "第 0 个任务名不对：%s", st.name ? st.name : "(null)");
    CHECK(st.stack_bytes == 3072u, "stack_bytes 不对：%u", (unsigned)st.stack_bytes);
    if (st.measured) {
        CHECK(st.stack_free_min <= st.stack_bytes, "水位 %u 超过栈大小 %u",
              (unsigned)st.stack_free_min, (unsigned)st.stack_bytes);
    }
    char dbuf[160];
    CHECK(fnd_task_dump(dbuf, 8) == 0u, "cap 不足应返回 0");
    CHECK(fnd_task_dump(dbuf, sizeof(dbuf)) > 0u, "fnd_task_dump 失败");
    CHECK(strstr(dbuf, "worker1") != NULL, "dump 缺 worker1：%s", dbuf);
    CHECK(fnd_task_get_stat(99, &st) == FND_E_NOOPS, "越界 idx 应 NOOPS");

    for (int i = 0; i < 2; i++)
        CHECK(osal_sem_wait(g_task_sem, 1000000) == OSAL_OK, "任务未执行");

    fnd_task_reset();
    t_pass();
}

/* ═════════════ F5 配置服务 ═════════════ */

static void test_config(void)
{
    t_begin("F5 配置服务");

    fnd_config_reset();

    uint32_t v = 0;
    CHECK(fnd_config_get_u32("net.port", &v, 1883) == FND_OK, "get 默认值失败");
    CHECK(v == 1883, "默认值未生效（%u）", (unsigned)v);

    CHECK(fnd_config_set_u32("net.port", 8883) == FND_OK, "set 失败");
    CHECK(fnd_config_get_u32("net.port", &v, 1883) == FND_OK && v == 8883,
          "set 后读回不对（%u）", (unsigned)v);

    /* 值 0 必须能与"未设置"区分开 */
    CHECK(fnd_config_set_u32("app.flag", 0) == FND_OK, "set 0 失败");
    CHECK(fnd_config_get_u32("app.flag", &v, 123) == FND_OK && v == 0,
          "值为 0 时被默认值覆盖了");

    char buf[32] = {0};
    CHECK(fnd_config_get_str("ota.url", buf, sizeof(buf), "https://a") == FND_OK, "get str 失败");
    CHECK(strcmp(buf, "https://a") == 0, "字符串默认值不对：%s", buf);
    CHECK(fnd_config_set_str("ota.url", "https://b") == FND_OK, "set str 失败");
    CHECK(fnd_config_get_str("ota.url", buf, sizeof(buf), "x") == FND_OK &&
          strcmp(buf, "https://b") == 0, "字符串 set 后读回不对");

    /* 截断而不是溢出 */
    char small[4] = {0};
    CHECK(fnd_config_get_str("ota.url", small, sizeof(small), "x") == FND_OK, "短缓冲 get 失败");
    CHECK(strlen(small) == 3, "短缓冲未按 len 截断（len=%u）", (unsigned)strlen(small));

    fnd_config_reset();
    t_pass();
}

/* ═════════════ F6 设备管理器降级 ═════════════ */

static void test_devmgr(void)
{
    t_begin("F6 设备管理器降级路径");

    CHECK(fnd_devmgr_get_role("no.such.role") == NULL, "不存在的角色竟然拿到了句柄");
    CHECK(fnd_devmgr_get_ops("no.such.role", "gpio") == NULL, "不存在的角色竟然拿到了 ops");
    CHECK(fnd_devmgr_has_role("no.such.role") == 0, "has_role 应返回 0");

    /* 三级降级策略（09 §3.1）：缺失时的返回值必须不同 */
    CHECK(fnd_devmgr_require("no.such.role", FND_DEV_REQUIRED) == FND_E_NODEV,
          "REQUIRED 缺失应返回 FND_E_NODEV");
    CHECK(fnd_devmgr_require("no.such.role", FND_DEV_DEGRADED) == FND_E_UNSUP,
          "DEGRADED 缺失应返回 FND_E_UNSUP");
    CHECK(fnd_devmgr_require("no.such.role", FND_DEV_OPTIONAL) == FND_OK,
          "OPTIONAL 缺失应静默通过");

    t_pass();
}

/* ═════════════ F7 Ability 反复启停 1000 次（A3）═════════════ */

static int      g_ab_starts, g_ab_stops;
static volatile int g_ab_events;

static void ab_evt(fnd_topic_t t, const void *d, size_t l, void *a)
{
    (void)t; (void)d; (void)l; (void)a;
    g_ab_events++;
}

static int ab_create(void) { return 0; }

static int ab_start(void)
{
    g_ab_starts++;
    /* 每次 start 订阅一次：若 on_stop 不配对退订，订阅表会 1000 次后耗尽 */
    return (fnd_event_subscribe(FND_TOPIC_SYS_HEARTBEAT, ab_evt, NULL) == FND_OK) ? 0 : -1;
}

static void ab_stop(void)
{
    g_ab_stops++;
    (void)fnd_event_unsubscribe(FND_TOPIC_SYS_HEARTBEAT, ab_evt, NULL);
}

static void ab_destroy(void) { }

static const fnd_ability_t g_test_ability = {
    .name = "ability.test", .on_create = ab_create,
    .on_start = ab_start, .on_stop = ab_stop, .on_destroy = ab_destroy,
};

static void test_ability_restart(void)
{
    t_begin("F7 Ability 启停 1000 次（A3/A4）");

    fnd_ability_reset();
    CHECK(fnd_event_init() == FND_OK, "事件初始化失败");
    CHECK(fnd_ability_register(&g_test_ability) == FND_OK, "注册 Ability 失败");
    CHECK(fnd_ability_register(&g_test_ability) == FND_E_STATE, "重名 Ability 未被拒绝");

    fnd_ab_state_t st;
    CHECK(fnd_ability_state("ability.test", &st) == FND_OK && st == FND_AB_IDLE,
          "初始状态应为 IDLE");

    CHECK(fnd_ability_start("ability.test") == FND_OK, "start 失败");
    CHECK(fnd_ability_state("ability.test", &st) == FND_OK && st == FND_AB_RUNNING,
          "start 后应为 RUNNING");
    CHECK(fnd_ability_running() == 1, "running 计数应为 1");

    uint32_t sub_after_start = fnd_event_subscriber_count();
    CHECK(sub_after_start >= 1, "start 未订阅事件");

    for (int i = 0; i < 1000; i++) {
        if (fnd_ability_stop("ability.test") != FND_OK) {
            t_fail("第 %d 次 stop 失败", i);
            return;
        }
        if (fnd_ability_start("ability.test") != FND_OK) {
            t_fail("第 %d 次 start 失败（订阅表可能已满）", i);
            return;
        }
    }

    /* 关键断言：1000 次之后订阅数必须回到初值，否则说明退订没配对 */
    CHECK(fnd_event_subscriber_count() == sub_after_start,
          "1000 次启停后订阅数 %u != 初值 %u（A3 泄漏）",
          (unsigned)fnd_event_subscriber_count(), (unsigned)sub_after_start);
    CHECK(g_ab_starts == 1001 && g_ab_stops == 1000,
          "启停次数不符：start=%d stop=%d（应为 1001/1000）", g_ab_starts, g_ab_stops);

    /* A4：销毁后不得再被启动 */
    fnd_ability_destroy_all();
    CHECK(fnd_ability_state("ability.test", &st) == FND_OK && st == FND_AB_DESTROYED,
          "destroy 后状态应为 DESTROYED");
    CHECK(fnd_ability_start("ability.test") == FND_E_STATE, "销毁后的 Ability 竟然能启动");

    fnd_ability_reset();
    t_pass();
}

/* ═════════════ F8 Ability 失败可见性（V0.3 W1）═════════════
 *
 * 断言的是"失败能被看见"：状态变 FAILED、错误码留存、dump 里能读到，
 * 且失败后能被 stop 回 STOPPED 再重试。不测"自动重启"——那是明确不做的。
 */

static int g_f8_start_rc = -7;      /* 让 on_start 可控地失败 */

static int  f8_create(void) { return 0; }
static int  f8_start(void)  { return g_f8_start_rc; }
static void f8_stop(void)   { }
static void f8_destroy(void){ }

static const fnd_ability_t g_f8_ability = {
    .name = "ability.bad", .on_create = f8_create,
    .on_start = f8_start, .on_stop = f8_stop, .on_destroy = f8_destroy,
};

static void test_ability_failed(void)
{
    t_begin("F8 Ability 失败可见性");

    fnd_ability_reset();
    CHECK(fnd_ability_register(&g_f8_ability) == FND_OK, "注册失败");

    fnd_ab_state_t st = FND_AB_IDLE;
    int32_t        err = 0;

    CHECK(fnd_ability_start("ability.bad") == FND_E_STATE, "on_start 返回非 0 时应失败");
    CHECK(fnd_ability_state("ability.bad", &st) == FND_OK && st == FND_AB_FAILED,
          "失败后状态应为 FAILED，实际 %s", fnd_ability_state_name(st));
    CHECK(fnd_ability_last_err("ability.bad", &err) == FND_OK && err == -7,
          "错误码未留存（err=%ld）", (long)err);

    /* FAILED 不允许直接重启（避免重启风暴），必须先 stop */
    CHECK(fnd_ability_start("ability.bad") == FND_E_STATE, "FAILED 状态下竟然能直接重启");
    CHECK(fnd_ability_stop("ability.bad") == FND_OK, "FAILED 状态应允许 stop（否则永远回不去）");
    CHECK(fnd_ability_state("ability.bad", &st) == FND_OK && st == FND_AB_STOPPED,
          "stop 后应为 STOPPED");

    /* 修好原因后能重新跑起来，且错误码清掉 */
    g_f8_start_rc = 0;
    CHECK(fnd_ability_start("ability.bad") == FND_OK, "原因消除后应能重新启动");
    CHECK(fnd_ability_last_err("ability.bad", &err) == FND_OK && err == 0,
          "成功启动后错误码应清零（err=%ld）", (long)err);

    /* dump 必须能被读出来（体检 P2 会用） */
    char dump[512];
    uint32_t n = fnd_ability_dump(dump, sizeof(dump));
    CHECK(n > 0 && strstr(dump, "ability.bad RUNNING") != NULL,
          "dump 内容不符：%s", n > 0 ? dump : "(空)");
    CHECK(fnd_ability_dump(dump, 4) == 0, "cap 不足时不应写半截");

    fnd_ability_destroy_all();
    fnd_ability_reset();
    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== Foundation 层验证（S1b）===\n");

    if (osal_init() != OSAL_OK) {
        printf("osal_init 失败\n");
        return 1;
    }

    test_service_bus();
    test_event_bus();
    test_lifecycle();
    test_tasks();
    test_config();
    test_devmgr();
    test_ability_restart();
    test_ability_failed();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
