/*
 * test_samgr.c —— 服务管理器（V0.7 V7-3 / V7-5）
 *
 * 为什么要这份用例：
 *   SAMGR 是 V0.7 新增的中枢，但组件要到 V0.7.1 才迁过来。如果不写这份用例，
 *   "编排 + 生命周期 + 依赖 + 重启限次"这四块逻辑会一直是**没被执行过的代码**——
 *   上线时才第一次跑，等于没有验证。
 *
 * 覆盖：
 *   S1 注册与状态           S6 依赖顺序
 *   S2 未就绪不可取         S7 依赖成环不挂死
 *   S3 start → READY        S8 AUTO 不允许运行期停
 *   S4 on_start 失败 → FAULT S9 restart 限次
 *   S5 run_stage 只起本阶段  S10 订阅通知 / find_by_cap / 兼容层 / 重复与容量
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "kal.h"
#include "fnd_err.h"
#include "samgr.h"

static int g_pass;
static int g_fail;

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    printf("  FAIL ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    g_fail++;
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)
#define PASS(msg) do { printf("  ok   %s\n", msg); g_pass++; } while (0)

/* ── 测试用服务桩 ── */
static int g_ops_table;                 /* 假装是某个服务的 ops 表 */

static int g_start_rc = FND_OK;
static int g_started;
static int g_stopped;

static int stub_start(void *ctx)
{
    (void)ctx;
    g_started++;
    return g_start_rc;
}

static int stub_stop(void *ctx)
{
    (void)ctx;
    g_stopped++;
    return FND_OK;
}

static const samgr_ops_t g_ops = { stub_start, stub_stop, NULL };

static void reset_all(void)
{
    samgr_reset();
    g_start_rc = FND_OK;
    g_started  = 0;
    g_stopped  = 0;
}

/* ═════════════ S1 注册与状态 ═════════════ */

static void test_register_state(void)
{
    reset_all();

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_EVENT;
    d.name  = "event";
    d.stage = (uint8_t)SAMGR_STAGE_SERVICE;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;
    d.ops   = &g_ops;

    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_state(SA_ID_EVENT) == SAMGR_REGISTERED, "注册后应为 REGISTERED");
    CHECK(samgr_count() == 1u, "计数应为 1");
    PASS("注册 → REGISTERED");
}

/* ═════════════ S2 未就绪不可取 ═════════════ */

static void test_get_before_start(void)
{
    reset_all();

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_CONFIG;
    d.name  = "config";
    d.stage = (uint8_t)SAMGR_STAGE_SERVICE;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;

    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_get(SA_ID_CONFIG) == NULL, "未 start 时 get 应返回 NULL");
    PASS("未就绪时 get 返回 NULL");
}

/* ═════════════ S3 start → READY ═════════════ */

static void test_start_ready(void)
{
    reset_all();

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_LOGR;
    d.name  = "log";
    d.stage = (uint8_t)SAMGR_STAGE_SERVICE;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;
    d.ops   = &g_ops;

    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_start(SA_ID_LOGR) == FND_OK, "start 失败");
    CHECK(samgr_state(SA_ID_LOGR) == SAMGR_READY, "应为 READY");
    CHECK(g_started == 1, "on_start 应被调用一次");
    CHECK(samgr_get(SA_ID_LOGR) == &g_ops_table, "READY 后应能取到接口");
    CHECK(samgr_wait(SA_ID_LOGR, 0) == FND_OK, "已就绪时 wait 应立即返回");
    PASS("start → READY，可取接口");
}

/* ═════════════ S4 on_start 失败 → FAULT ═════════════ */

static void test_start_fail_fault(void)
{
    reset_all();

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_NET;
    d.name  = "net";
    d.stage = (uint8_t)SAMGR_STAGE_DEVICE;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;
    d.ops   = &g_ops;

    g_start_rc = FND_E_STATE;

    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_start(SA_ID_NET) != FND_OK, "start 应失败");
    CHECK(samgr_state(SA_ID_NET) == SAMGR_FAULT, "失败后应为 FAULT");
    CHECK(samgr_get(SA_ID_NET) == NULL, "FAULT 时不可取接口");
    PASS("on_start 失败 → FAULT");
}

/* ═════════════ S5 run_stage 只起本阶段 ═════════════ */

static void test_run_stage(void)
{
    reset_all();

    samgr_sa_desc_t a, b;
    memset(&a, 0, sizeof(a));
    a.id = SA_ID_CONFIG;
    a.name = "config";
    a.stage = (uint8_t)SAMGR_STAGE_SERVICE;
    a.flags = SA_F_AUTO;
    a.iface = &g_ops_table;

    memset(&b, 0, sizeof(b));
    /* V0.8：SA_ID_SENSOR 已被真实 sensor 服务占用，样例改用空闲 ID（0x0F02） */
    b.id = (samgr_id_t)0x0F02u;
    b.name = "sensor";
    b.stage = (uint8_t)SAMGR_STAGE_DEVICE;
    b.flags = SA_F_AUTO;
    b.iface = &g_ops_table;

    CHECK(samgr_register(&a) == FND_OK, "注册 a 失败");
    CHECK(samgr_register(&b) == FND_OK, "注册 b 失败");

    CHECK(samgr_run_stage(SAMGR_STAGE_SERVICE) == FND_OK, "run_stage(SERVICE) 失败");
    CHECK(samgr_state(SA_ID_CONFIG) == SAMGR_READY, "SERVICE 阶段应起 config");
    CHECK(samgr_state(b.id) == SAMGR_REGISTERED, "DEVICE 阶段的 sensor 样例不该被起");
    PASS("run_stage 只起本阶段");
}

/* ═════════════ S5b AUTO 且无 on_start：编排仍应拉起 ═════════════
 *
 * dist 就是这个形态：samgr_register + SA_F_AUTO，但没有 ops/on_start
 * （它"注册即可用"，没有独立的启动动作）。start_with_deps 的判定是
 * "ops 或 on_start 为 NULL → rc 保持 FND_OK → 直接置 READY"。
 *
 * 这条用例锁住它：如果哪天有人把"无 on_start 一律 FAULT"写进 start_with_deps，
 * 板上的 dist 会永久停在 REGISTERED，samgr_get(SA_ID_DIST) 静默返回 NULL ——
 * 表现是"分布式没启用"，没人会想到根因在编排判据上。
 */
static void test_auto_without_ops(void)
{
    reset_all();

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_DIST;
    d.name  = "dist";
    d.stage = (uint8_t)SAMGR_STAGE_READY;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;
    /* ops 故意留 NULL */

    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_state(SA_ID_DIST) == SAMGR_REGISTERED, "注册后应为 REGISTERED");

    CHECK(samgr_run_stage(SAMGR_STAGE_READY) == FND_OK, "run_stage(READY) 失败");
    CHECK(samgr_state(SA_ID_DIST) == SAMGR_READY, "无 on_start 的 AUTO 服务也应被拉起");
    CHECK(samgr_get(SA_ID_DIST) == &g_ops_table, "拉起后应能取到接口");

    /* 边界：这类服务不允许停。没有 on_start 就没有"重新拉起"的路径，
     * AUTO 又由编排统一管 —— 允许停等于给一个单向不可逆操作。 */
    CHECK(samgr_stop(SA_ID_DIST) == FND_E_STATE, "AUTO 服务不该允许 stop");
    PASS("AUTO 无 on_start → 编排拉起，且不可停");
}

/* ═════════════ S6 依赖顺序 ═════════════ */

static const samgr_id_t DEPS_CFG[] = { SA_ID_CONFIG, 0 };

static void test_deps(void)
{
    reset_all();

    samgr_sa_desc_t a, b;
    memset(&a, 0, sizeof(a));
    a.id = SA_ID_CONFIG;
    a.name = "config";
    a.stage = (uint8_t)SAMGR_STAGE_SERVICE;
    a.flags = SA_F_AUTO;
    a.iface = &g_ops_table;
    a.ops   = &g_ops;

    memset(&b, 0, sizeof(b));
    b.id = SA_ID_FS;
    b.name = "fs";
    b.stage = (uint8_t)SAMGR_STAGE_DEVICE;
    b.flags = SA_F_AUTO;
    b.iface = &g_ops_table;
    b.ops   = &g_ops;
    b.deps  = DEPS_CFG;          /* fs 依赖 config */

    CHECK(samgr_register(&a) == FND_OK, "注册 a 失败");
    CHECK(samgr_register(&b) == FND_OK, "注册 b 失败");
    CHECK(samgr_start(SA_ID_FS) == FND_OK, "start fs 失败");
    CHECK(samgr_state(SA_ID_CONFIG) == SAMGR_READY, "依赖应先被拉起");
    CHECK(samgr_state(SA_ID_FS) == SAMGR_READY, "自身也应 READY");
    PASS("依赖先起");
}

/* ═════════════ S7 依赖成环不挂死 ═════════════ */

static const samgr_id_t CYC_A[] = { SA_ID_FS, 0 };
static const samgr_id_t CYC_B[] = { SA_ID_OTA, 0 };

static void test_cycle(void)
{
    reset_all();

    samgr_sa_desc_t a, b;
    memset(&a, 0, sizeof(a));
    a.id = SA_ID_OTA;
    a.name = "ota";
    a.stage = (uint8_t)SAMGR_STAGE_READY;
    a.flags = SA_F_AUTO;
    a.iface = &g_ops_table;
    a.deps  = CYC_B;             /* ota → fs */

    memset(&b, 0, sizeof(b));
    b.id = SA_ID_FS;
    b.name = "fs";
    b.stage = (uint8_t)SAMGR_STAGE_DEVICE;
    b.flags = SA_F_AUTO;
    b.iface = &g_ops_table;
    b.deps  = CYC_A;             /* fs → ota */

    CHECK(samgr_register(&a) == FND_OK, "注册 a 失败");
    CHECK(samgr_register(&b) == FND_OK, "注册 b 失败");

    /* 不崩、不死循环即算通过。start 的返回值不作要求：
     * STARTING 时返回 OK（由 depth 上限兜住），最终两者都进 READY 或 FAULT 都合理。 */
    (void)samgr_start(SA_ID_OTA);
    samgr_state_t s1 = samgr_state(SA_ID_OTA);
    samgr_state_t s2 = samgr_state(SA_ID_FS);
    CHECK(s1 != SAMGR_NONE && s2 != SAMGR_NONE, "环不该让状态变成 NONE");
    PASS("依赖成环不挂死");
}

/* ═════════════ S8 AUTO 不允许运行期停 ═════════════ */

static void test_auto_no_stop(void)
{
    reset_all();

    samgr_sa_desc_t a;
    memset(&a, 0, sizeof(a));
    a.id = SA_ID_KV;
    a.name = "kv";
    a.stage = (uint8_t)SAMGR_STAGE_DEVICE;
    a.flags = SA_F_AUTO;
    a.iface = &g_ops_table;
    a.ops   = &g_ops;

    CHECK(samgr_register(&a) == FND_OK, "注册失败");
    CHECK(samgr_start(SA_ID_KV) == FND_OK, "start 失败");
    CHECK(samgr_stop(SA_ID_KV) == FND_E_STATE, "AUTO 服务不该允许停");
    CHECK(samgr_state(SA_ID_KV) == SAMGR_READY, "状态不该变");
    PASS("AUTO 不允许运行期停");

    /* 非 AUTO 可以停 */
    reset_all();
    samgr_sa_desc_t b;
    memset(&b, 0, sizeof(b));
    b.id = SA_ID_PROTO;
    b.name = "proto";
    b.stage = (uint8_t)SAMGR_STAGE_READY;
    b.flags = SA_F_ONDEMAND;
    b.iface = &g_ops_table;
    b.ops   = &g_ops;

    CHECK(samgr_register(&b) == FND_OK, "注册失败");
    CHECK(samgr_start(SA_ID_PROTO) == FND_OK, "start 失败");
    CHECK(samgr_stop(SA_ID_PROTO) == FND_OK, "非 AUTO 应允许停");
    CHECK(samgr_state(SA_ID_PROTO) == SAMGR_STOPPED, "应为 STOPPED");
    CHECK(g_stopped == 1, "on_stop 应被调用");
    PASS("非 AUTO 可停 → STOPPED");

    /* 停掉之后必须能重新拉起：否则 stop 是单向不可逆的操作，
     * "服务停了"和"服务丢了"在外部看起来完全一样。 */
    CHECK(samgr_get(SA_ID_PROTO) == &g_ops_table, "停掉后 get 应能重新拉起");
    CHECK(samgr_state(SA_ID_PROTO) == SAMGR_READY, "重新拉起后应为 READY");
    PASS("stop 后 get 可重新拉起");
}

/* ═════════════ S8b 没有 on_start 的服务禁止 stop ═════════════ */

/* register_ready 那批基础服务没有 ops，也就没有"重新初始化"的路径。
 * 允许它们停 = 给了一个拉不回来的操作。 */
static void test_ready_no_stop(void)
{
    reset_all();

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_NET;
    d.name  = "net";
    d.iface = &g_ops_table;          /* 故意不给 ops */
    d.ops   = NULL;

    CHECK(samgr_register_ready(&d) == FND_OK, "兼容注册失败");
    CHECK(samgr_state(SA_ID_NET) == SAMGR_READY, "注册即应 READY");
    CHECK(samgr_stop(SA_ID_NET) == FND_E_STATE, "没有 on_start 的服务不该允许停");
    CHECK(samgr_state(SA_ID_NET) == SAMGR_READY, "状态不该变");
    PASS("无 on_start 的服务禁止 stop");
}

/* ═════════════ S9 restart 限次 ═════════════ */

static void test_restart_limit(void)
{
    reset_all();

    /* V0.8：SA_ID_GUI 已被真实 gui 服务占用，样例改用空闲 ID（0x0F05） */
    samgr_sa_desc_t a;
    memset(&a, 0, sizeof(a));
    a.id = (samgr_id_t)0x0F05u;
    a.name = "gui";
    a.stage = (uint8_t)SAMGR_STAGE_READY;
    a.flags = SA_F_AUTO;
    a.iface = &g_ops_table;
    a.ops   = &g_ops;

    CHECK(samgr_register(&a) == FND_OK, "注册失败");
    CHECK(samgr_start(a.id) == FND_OK, "首次 start 失败");

    /* 窗口内连续 restart：第 1 次计数为 1，之后 2、3 允许，第 4 次超限 */
    int last = FND_OK;
    for (int i = 0; i < SAMGR_RESTART_MAX + 1; i++)
        last = samgr_restart(a.id);

    CHECK(last != FND_OK, "超限后应拒绝");
    CHECK(samgr_state(a.id) == SAMGR_FAULT, "超限后应为 FAULT");
    PASS("restart 超限 → FAULT");
}

/* ═════════════ S10 订阅 / find_by_cap / 兼容层 / 重复与容量 ═════════════ */

static int g_events;
static samgr_id_t g_last_id;

static void on_state(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)from;
    (void)to;
    g_events++;
    g_last_id = id;
}

static void test_misc(void)
{
    reset_all();
    g_events = 0;

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id = SA_ID_DIST;
    d.name = "dist";
    d.stage = (uint8_t)SAMGR_STAGE_READY;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;
    d.caps  = 0x03u;

    CHECK(samgr_subscribe_state(on_state) == FND_OK, "订阅失败");
    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_start(SA_ID_DIST) == FND_OK, "start 失败");
    CHECK(g_events >= 1, "应收到状态变化通知");
    CHECK(g_last_id == SA_ID_DIST, "通知里的 ID 不对");
    PASS("状态订阅收到通知");

    CHECK(samgr_find_by_cap(0x01u) == SA_ID_DIST, "find_by_cap 应找到");
    CHECK(samgr_find_by_cap(0x08u) == 0u, "能力位不满足应返回 0");
    PASS("find_by_cap");

    /* 兼容层：注册即就绪 */
    reset_all();
    samgr_sa_desc_t c;
    memset(&c, 0, sizeof(c));
    c.name = "compat";
    c.iface_type = "compat_if";
    c.iface = &g_ops_table;

    CHECK(samgr_register_ready(&c) == FND_OK, "兼容注册失败");
    CHECK(samgr_get_by_name("compat", "compat_if") == &g_ops_table, "兼容查找应直接可取");
    PASS("兼容层：注册即就绪");

    /* 重复 ID / 容量 */
    reset_all();
    samgr_sa_desc_t e1, e2;
    memset(&e1, 0, sizeof(e1));
    e1.id = SA_ID_FS;
    e1.name = "fs";
    e1.iface = &g_ops_table;
    memset(&e2, 0, sizeof(e2));
    e2.id = SA_ID_FS;
    e2.name = "fs2";
    e2.iface = &g_ops_table;

    CHECK(samgr_register(&e1) == FND_OK, "注册失败");
    CHECK(samgr_register(&e2) == FND_E_STATE, "重复 ID 应被拒");
    PASS("重复 ID 被拒");

    reset_all();
    char names[SAMGR_MAX][8];
    for (uint32_t i = 0; i < SAMGR_MAX; i++) {
        snprintf(names[i], sizeof(names[i]), "s%u", (unsigned)i);
        samgr_sa_desc_t x;
        memset(&x, 0, sizeof(x));
        x.id = (samgr_id_t)(0x0100u + i);
        x.name = names[i];
        x.iface = &g_ops_table;
        CHECK(samgr_register(&x) == FND_OK, "第 %u 个注册失败", (unsigned)i);
    }
    samgr_sa_desc_t over;
    memset(&over, 0, sizeof(over));
    over.id = (samgr_id_t)(0x0100u + SAMGR_MAX);
    over.name = "over";
    over.iface = &g_ops_table;
    CHECK(samgr_register(&over) == FND_E_NOMEM, "超容量应返回 NOMEM");
    PASS("容量上限返回 NOMEM");
}

/* ═════════════ S11 多订阅者（V0.8 / V8-19）═════════════ */

static int g_sub_a, g_sub_b;

static void on_state_a(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)id; (void)from; (void)to;
    g_sub_a++;
}

static void on_state_b(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)id; (void)from; (void)to;
    g_sub_b++;
}

static void on_state_c(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)id; (void)from; (void)to;
}
static void on_state_d(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)id; (void)from; (void)to;
}
static void on_state_e(samgr_id_t id, samgr_state_t from, samgr_state_t to)
{
    (void)id; (void)from; (void)to;
}

static void test_multi_subscribe(void)
{
    reset_all();
    g_sub_a = 0;
    g_sub_b = 0;

    CHECK(samgr_subscribe_state(on_state_a) == FND_OK, "订阅 a 失败");
    CHECK(samgr_subscribe_state(on_state_b) == FND_OK, "订阅 b 失败");
    /* 重复订阅同一回调幂等，不重复计数、不占槽 */
    CHECK(samgr_subscribe_state(on_state_a) == FND_OK, "重复订阅应幂等 OK");

    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id    = SA_ID_DIST;
    d.name  = "dist";
    d.stage = (uint8_t)SAMGR_STAGE_READY;
    d.flags = SA_F_AUTO;
    d.iface = &g_ops_table;

    CHECK(samgr_register(&d) == FND_OK, "注册失败");
    CHECK(samgr_start(SA_ID_DIST) == FND_OK, "start 失败");
    CHECK(g_sub_a == 1 && g_sub_b == 1,
          "两个订阅者都应收到通知（a=%d b=%d）", g_sub_a, g_sub_b);

    /* 容量：SAMGR_STATE_SUBS 满后返回 FND_E_FULL */
    CHECK(samgr_subscribe_state(on_state_c) == FND_OK, "订阅 c 失败");
    CHECK(samgr_subscribe_state(on_state_d) == FND_OK, "订阅 d 失败");
    if (SAMGR_STATE_SUBS <= 4)
        CHECK(samgr_subscribe_state(on_state_e) == FND_E_FULL, "表满应返回 FND_E_FULL");

    /* reset 后订阅表清空 */
    samgr_reset();
    CHECK(samgr_subscribe_state(on_state_a) == FND_OK, "reset 后应可重新订阅");
    PASS("多订阅者（>=2）全部收到通知");
}

/* ═════════════ S12 samgr_wait 多 waiter 并发（V0.8 欠测 G-5）═════════════ */

static volatile int g_wait_done;
static volatile int g_wait_rc[2];
static uint64_t     g_wait_tcb[2][64];
static uint8_t      g_wait_stack[2][4096] __attribute__((aligned(16)));

static void wait_worker(void *arg)
{
    uint32_t idx = (uint32_t)(uintptr_t)arg;
    g_wait_rc[idx] = samgr_wait((samgr_id_t)0x0F06u, 2000000ull);
    g_wait_done++;
    osal_thread_exit();          /* C4：线程体不得 return */
}

static void test_multi_waiter(void)
{
    reset_all();
    g_wait_done = 0;
    g_wait_rc[0] = g_wait_rc[1] = 999;

    samgr_sa_desc_t a;
    memset(&a, 0, sizeof(a));
    a.id    = (samgr_id_t)0x0F06u;
    a.name  = "wait.svc";
    a.stage = (uint8_t)SAMGR_STAGE_READY;
    a.flags = 0;
    a.iface = &g_ops_table;
    a.ops   = &g_ops;
    CHECK(samgr_register(&a) == FND_OK, "注册失败");

    osal_thread_t th[2];
    for (int i = 0; i < 2; i++) {
        osal_thread_cfg_t cfg = {
            .name = (i == 0) ? "waiter0" : "waiter1",
            .fn = wait_worker, .arg = (void *)(uintptr_t)i,
            .stack_bytes = 4096, .prio = 2, .flags = 0,
        };
        CHECK(osal_thread_create_static(&th[i], &cfg,
                                        g_wait_stack[i], g_wait_tcb[i]) == OSAL_OK,
              "waiter 线程 %d 创建失败", i);
    }

    /* 两个 waiter 都应真正阻塞在 wait 上（未 start 不应该返回） */
    for (int i = 0; i < 50; i++) (void)osal_thread_sleep_us(1000, NULL);
    CHECK(g_wait_done == 0, "服务未就绪时 waiter 不该返回（done=%d）", g_wait_done);

    CHECK(samgr_start(a.id) == FND_OK, "start 失败");

    for (int i = 0; i < 500 && g_wait_done < 2; i++) (void)osal_thread_sleep_us(1000, NULL);
    CHECK(g_wait_done == 2, "两个 waiter 未全部被唤醒（done=%d）", g_wait_done);
    CHECK(g_wait_rc[0] == FND_OK && g_wait_rc[1] == FND_OK,
          "waiter 返回码不对（%d / %d）", g_wait_rc[0], g_wait_rc[1]);

    for (int i = 0; i < 2; i++) (void)osal_thread_delete(th[i]);
    PASS("samgr_wait 多 waiter 并发全部唤醒");
}

int main(void)
{
    printf("══ SAMGR 用例 ══\n");

    test_register_state();
    test_get_before_start();
    test_start_ready();
    test_start_fail_fault();
    test_run_stage();
    test_auto_without_ops();
    test_deps();
    test_cycle();
    test_auto_no_stop();
    test_ready_no_stop();
    test_restart_limit();
    test_misc();
    test_multi_subscribe();
    test_multi_waiter();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
