/*
 * test_capacity.c —— 容量上限压测（V0.1 T4 / G5）
 *
 * 压测的目的**不是**证明"能撑住很多"，而是证明到达上限时：
 *   1. 返回明确的错误码，不是静默成功、不是越界写、不是崩
 *   2. 失败是**干净**的：已注册的对象仍然可用，计数不变
 *   3. 释放后槽位能回来（不泄漏）
 *
 * 五项上限（源码常量，非本文件自定）：
 *   订阅  FND_EVT_SUBS   = 16   （foundation/src/event_bus.c）
 *   任务  FND_TASK_MAX   = 6    （foundation/include/fnd_task.h）
 *   服务  SAMGR_MAX      = 32   （foundation/include/samgr.h，经 samgr_capacity() 读；
 *                                V0.7 起容量由 SAMGR 提供，FND_SVC_MAX 已不存在）
 *   Ability FND_ABILITY_MAX = 8 （foundation/include/fnd_ability.h）
 *   设备  HDF_MAX_DEVICES = 32  （driver/framework/core/hdf_internal.h）
 *
 * 顺序有讲究：订阅表先建（fnd_event_init 会占 1 个任务槽），之后任务压测
 * 才能真实反映"共享池被占掉一格"——顺序反过来会得到一个假的上限。
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <stdint.h>

#include "kal.h"
#include "fnd_err.h"
#include "samgr.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#include "fnd_task.h"
#include "fnd_ability.h"

#include "driver_framework.h"
#include "hdf_internal.h"      /* HDF_MAX_DEVICES：容量本身必须来自源码，不能抄数字 */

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

/* ═════════════ C1 订阅表（16）═════════════ */

static int g_sink_calls;

static void sub_sink(fnd_topic_t topic, const void *data, size_t len, void *arg)
{
    (void)topic; (void)data; (void)len; (void)arg;
    g_sink_calls++;
}

static void test_event_sub_capacity(void)
{
    t_begin("C1 订阅表上限");

    /* 同一 handler + 不同 arg 视为不同订阅（去重键是 topic+h+arg） */
    uint32_t n = 0;
    int rc = FND_OK;
    for (uint32_t i = 0; i < 64; i++) {                 /* 上限之外再多试几轮 */
        rc = fnd_event_subscribe(FND_TOPIC_SYS_TICK, sub_sink, (void *)(uintptr_t)(i + 1u));
        if (rc != FND_OK) break;
        n++;
    }

    CHECK(rc == FND_E_FULL, "满表时应返回 FND_E_FULL，实际 %d", rc);
    CHECK(n == 16u, "订阅表上限应为 16，实际接受 %u 条", (unsigned)n);
    CHECK(fnd_event_subscriber_count() == n, "计数与实际接受数不一致");

    /* 重复订阅必须被拒（泄漏的典型来源） */
    CHECK(fnd_event_subscribe(FND_TOPIC_SYS_TICK, sub_sink, (void *)(uintptr_t)1) == FND_E_STATE,
          "重复订阅未被拒绝");

    /* 满表时失败要干净：已订阅的仍然在，计数不变 */
    CHECK(fnd_event_subscriber_count() == n, "拒绝后计数被改动");

    /* 全部退订，槽位必须回来 */
    for (uint32_t i = 0; i < n; i++)
        (void)fnd_event_unsubscribe(FND_TOPIC_SYS_TICK, sub_sink, (void *)(uintptr_t)(i + 1u));
    CHECK(fnd_event_subscriber_count() == 0, "全部退订后计数未归零");

    CHECK(fnd_event_subscribe(FND_TOPIC_SYS_TICK, sub_sink, (void *)(uintptr_t)99) == FND_OK,
          "退订后无法再订阅（槽位泄漏）");
    (void)fnd_event_unsubscribe(FND_TOPIC_SYS_TICK, sub_sink, (void *)(uintptr_t)99);

    t_pass();
}

/* ═════════════ C2 任务表（6）═════════════ */

static osal_sem_t g_hold;          /* 让压测任务永远阻塞，槽位才算"被占" */
static uint8_t    g_hold_mem[128]; /* 静态信号量存储：OSAL 不用堆 */

static void hold_worker(void *arg)
{
    (void)arg;
    (void)osal_sem_wait(g_hold, 0xFFFFFFFFFFFFFFFFull);   /* 永不超时 */
    /* 万一被唤醒也不许 return（C4：线程函数返回即违规） */
    for (;;) { (void)osal_thread_sleep_us(100000, NULL); }
}

static void test_task_capacity(void)
{
    t_begin("C2 任务表上限");

    CHECK(osal_sem_create_static(&g_hold, "cap_hold", 0, 1, (void *)g_hold_mem) == OSAL_OK,
          "阻塞用信号量创建失败");

    uint32_t spawned = 0;
    /* 基线：C1 建事件总线时已 spawn 了一条 dispatch 线程，占掉 1 格。
     * 断言必须用"基线 + 本次创建 == 上限"，不能假设基线为 0。 */
    const uint32_t base = fnd_task_count();
    int rc = FND_OK;
    /* 上限之外再多试两轮：确认拒绝是稳定的，不是"碰巧满一次" */
    for (uint32_t i = 0; i < FND_TASK_MAX + 2u; i++) {
        const fnd_task_cfg_t cfg = {
            .name = "capt", .fn = hold_worker, .arg = NULL,
            .stack_bytes = 0, .prio = 3, .owner = "test.capacity",
        };
        rc = fnd_task_spawn(&cfg);
        if (rc != FND_OK) break;
        spawned++;
    }

    CHECK(rc == FND_E_FULL, "任务满时应返回 FND_E_FULL，实际 %d", rc);
    CHECK(fnd_task_count() == FND_TASK_MAX,
          "任务计数 %u != 上限 %u", (unsigned)fnd_task_count(), (unsigned)FND_TASK_MAX);
    CHECK(base + spawned == FND_TASK_MAX,
          "已有 %u + 本次创建 %u != 上限 %u",
          (unsigned)base, (unsigned)spawned, (unsigned)FND_TASK_MAX);

    /* 栈总占用不得超过预算（FND_TASK_POOL_BUDGET = 24 KB） */
    CHECK(fnd_task_stack_total() <= FND_TASK_POOL_BUDGET,
          "栈总占用 %u 超预算 %u",
          (unsigned)fnd_task_stack_total(), (unsigned)FND_TASK_POOL_BUDGET);

    t_pass();
}

/* ═════════════ C3 服务表（24）═════════════ */

static int g_dummy_iface;

static void test_service_capacity(void)
{
    t_begin("C3 服务表上限");

    const uint32_t cap = samgr_capacity();
    CHECK(cap > 0, "服务容量为 0");

    static char names[64][12];
    uint32_t n = 0;
    int rc = FND_OK;
    for (uint32_t i = 0; i < cap + 2u; i++) {
        snprintf(names[i], sizeof(names[i]), "svc.%u", (unsigned)i);
        const samgr_sa_desc_t d = {
            .name = names[i], .iface_type = "cap_iface", 
            .iface = &g_dummy_iface, .flags = 0,
        };
        rc = samgr_register_ready(&d);
        if (rc != FND_OK) break;
        n++;
    }

    CHECK(rc == FND_E_NOMEM, "服务满时应返回 FND_E_NOMEM，实际 %d", rc);
    CHECK(n == cap, "服务表上限 %u，实际接受 %u 条", (unsigned)cap, (unsigned)n);
    CHECK(samgr_count() == cap, "计数与容量不一致");

    /* 满表时仍能按名取到最后注册的那个 —— 失败不能破坏已有条目 */
    CHECK(samgr_get_by_name(names[cap - 1u], "cap_iface") == (const void *)&g_dummy_iface,
          "满表后取不到已注册服务（表被破坏）");

    /* 双键重复拒绝 */
    const samgr_sa_desc_t dup = {
        .name = names[0], .iface_type = "cap_iface", 
        .iface = &g_dummy_iface, .flags = 0,
    };
    CHECK(samgr_register_ready(&dup) == FND_E_STATE, "重复注册未被拒绝");

    samgr_reset();
    CHECK(samgr_count() == 0, "reset 后计数未归零");

    t_pass();
}

/* ═════════════ C4 Ability 表（8）═════════════ */

static int  ab_noop(void) { return 0; }
static void ab_void(void) { }

static void test_ability_capacity(void)
{
    t_begin("C4 Ability 表上限");

    /* 名字必须静态：注册时结构体被整体拷贝，但 name 只存指针 */
    static char names[FND_ABILITY_MAX + 2u][10];
    fnd_ability_t ab = { .on_create = ab_noop, .on_start = ab_noop,
                         .on_stop = ab_void, .on_destroy = ab_void };

    uint32_t n = 0;
    int rc = FND_OK;
    for (uint32_t i = 0; i < FND_ABILITY_MAX + 2u; i++) {
        snprintf(names[i], sizeof(names[i]), "cap.ab.%u", (unsigned)i);
        ab.name = names[i];
        rc = fnd_ability_register(&ab);
        if (rc != FND_OK) break;
        n++;
    }

    CHECK(rc == FND_E_FULL, "Ability 满时应返回 FND_E_FULL，实际 %d", rc);
    CHECK(n == FND_ABILITY_MAX, "Ability 上限 %u，实际接受 %u 个",
          (unsigned)FND_ABILITY_MAX, (unsigned)n);
    CHECK(fnd_ability_count() == FND_ABILITY_MAX, "计数与上限不一致");

    ab.name = names[0];
    CHECK(fnd_ability_register(&ab) == FND_E_STATE, "重名 Ability 未被拒绝");

    t_pass();
}

/* ═════════════ C5 设备表（32）═════════════ */

/* 必须静态存储：hdf_device_register() 只保存**指针**，传栈上临时对象
 * 会得到一个悬垂描述符——注册成功、hdf_init 时才炸，极难定位。 */
static hdf_device_desc_t g_devs[HDF_MAX_DEVICES + 2];
static char              g_paths[HDF_MAX_DEVICES + 2][16];

static void test_device_capacity(void)
{
    t_begin("C5 设备表上限");

    uint32_t n = 0;
    int rc = HDF_OK;
    for (uint32_t i = 0; i < HDF_MAX_DEVICES + 2u; i++) {
        snprintf(g_paths[i], sizeof(g_paths[i]), "/dev/cap%u", (unsigned)i);
        g_devs[i] = (hdf_device_desc_t){
            .path = g_paths[i], .driver = "cap_dummy", .init_level = 1,
        };
        rc = hdf_device_register(&g_devs[i]);
        if (rc != HDF_OK) break;
        n++;
    }

    CHECK(rc == HDF_E_NOMEM, "设备表满时应返回 HDF_E_NOMEM，实际 %d", rc);
    CHECK(n == HDF_MAX_DEVICES, "设备表上限 %u，实际接受 %u 条",
          (unsigned)HDF_MAX_DEVICES, (unsigned)n);
    CHECK(hdf_device_count() == HDF_MAX_DEVICES, "设备计数与上限不一致");

    /* 非法描述符必须被拦在门外，且不占槽位 */
    static hdf_device_desc_t bad = { .path = NULL, .driver = "x", .init_level = 1 };
    CHECK(hdf_device_register(&bad) == HDF_E_INVAL, "空路径未被拒绝");
    CHECK(hdf_device_count() == HDF_MAX_DEVICES, "拒绝后计数被改动");

    t_pass();
}

/* ═════════════ main ═════════════ */

int main(void)
{
    printf("=== 容量上限压测（T4）===\n");

    if (osal_init() != OSAL_OK) {
        printf("osal_init 失败\n");
        return 1;
    }

    test_event_sub_capacity();   /* 先建订阅：fnd_event_init 会占 1 个任务槽 */
    test_task_capacity();        /* 因此这里断言的是"共享池的真实上限" */
    test_service_capacity();
    test_ability_capacity();
    test_device_capacity();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
