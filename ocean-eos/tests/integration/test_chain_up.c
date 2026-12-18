/*
 * test_chain_up.c —— 上行回传链路集成测试（下层 → 上层，逐层留痕）
 *
 * 链路：
 *   最底层 mock sensor 器件（HDF sensor_ops->read）
 *     └─ sensor 子系统定时采样（50 ms timer）→ 阈值判断   [foundation/sensor]
 *          └─ sensor_subscribe 回调 + fnd_event_publish   [foundation/event]
 *               └─ 事件线程异步派发
 *                    └─ fnd_app_ctx 订阅回调              [framework/ctx]
 *                         └─ App 回调（收到 sensor_event_t）[app]
 *
 * 判据：时间戳满足 T_driver ≤ T_sensor ≤ T_app；载荷 name/value/reason 正确；
 *       App destroy 后 ctx 自动退订（A4）且不再收到事件。
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kal.h"
#include "fnd_err.h"
#include "fnd_devmgr.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#include "sensor.h"
#include "samgr.h"

#include "driver_framework.h"
#include "app.h"
#include "launcher.h"

static uint64_t g_t0;
static int g_pass, g_fail;
static int g_step;
static const int g_total = 7;

static void tr(const char *tag, const char *fmt, ...)
{
    printf("[UP][t=%6llu us] %-14s ", (unsigned long long)(osal_time_us() - g_t0), tag);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static void step_begin(const char *name)
{
    g_step++;
    printf("\n[UP][STEP %d/%d] %s ... 开始\n", g_step, g_total, name);
    fflush(stdout);
}

static void step_check(int ok, const char *detail)
{
    if (ok) {
        g_pass++;
        printf("[UP][STEP %d/%d] PASS  %s\n", g_step, g_total, detail);
    } else {
        g_fail++;
        printf("[UP][STEP %d/%d] FAIL  %s\n", g_step, g_total, detail);
    }
    fflush(stdout);
}

/* ─────────────────── 最底层：mock sensor 器件 ─────────────────── */

static volatile float g_mock_value = 20.0f;
static volatile int g_mock_reads;
static volatile uint64_t g_t_drv, g_t_sens, g_t_app;

static int mock_read(hdf_device_t dev, float *temp_c, float *rh)
{
    (void)dev;
    g_mock_reads++;
    float v = g_mock_value;
    if (v >= 30.0f && g_t_drv == 0) g_t_drv = osal_time_us() - g_t0;
    tr("LAYER L1 DRV", "HDF sensor_ops->read #%d value=%.2f", g_mock_reads, (double)v);
    if (temp_c != NULL) *temp_c = v;
    if (rh != NULL) *rh = 50.0f;
    return HDF_OK;
}

static const sensor_ops_t g_mock_ops = { mock_read, NULL, NULL };

static int mock_bind(hdf_device_t dev)
{
    dev->service_type = HDF_IFACE_SENSOR;
    dev->service_abi  = HDF_ABI_SENSOR;
    dev->service_ops  = &g_mock_ops;
    return HDF_OK;
}

static const hdf_driver_entry_t g_mock_driver = {
    .name = "chain_sensor_drv", .bind = mock_bind, .init = NULL, .release = NULL,
};

static const hdf_device_desc_t g_mock_desc = {
    .path = "/dev/mock/chain_sensor", .driver = "chain_sensor_drv",
    .role = "chain.sensor", .init_level = HDF_INIT_DEVICE,
};

/* ─────────────────── 中间层：sensor 回调 + 事件订阅 ─────────────────── */

static volatile int g_sensor_hits;
static float    g_sensor_value;
static uint8_t  g_sensor_reason;

static void on_sensor_cb(const char *name, float value, uint8_t reason, void *arg)
{
    (void)arg;
    g_sensor_hits++;
    g_sensor_value = value;
    g_sensor_reason = reason;
    if (g_t_sens == 0) g_t_sens = osal_time_us() - g_t0;
    tr("LAYER L2 SENSOR", "notify name=%s value=%.2f reason=%u（随后 fnd_event_publish）",
       name, (double)value, (unsigned)reason);
}

/* ─────────────────── 上层：framework App/ctx → App 回调 ─────────────────── */

static volatile int g_app_hits;
static volatile int g_app_bad;
static float    g_app_value;
static uint8_t  g_app_reason;
static char     g_app_name[SENSOR_NAME_MAX];
static int      g_create_calls, g_start_calls, g_stop_calls, g_destroy_calls;

static void on_sensor_event(fnd_topic_t topic, const void *data, size_t len, void *arg)
{
    (void)arg;
    if (topic != FND_TOPIC_SENSOR_SAMPLE || data == NULL || len != sizeof(sensor_event_t)) {
        g_app_bad++;
        tr("LAYER L5 APP", "收到异常事件 topic=0x%04X len=%u data=%p",
           (unsigned)topic, (unsigned)len, data);
        return;
    }
    const sensor_event_t *e = (const sensor_event_t *)data;
    g_app_hits++;
    g_app_value = e->value;
    g_app_reason = e->reason;
    memcpy(g_app_name, e->name, sizeof(g_app_name));
    g_app_name[SENSOR_NAME_MAX - 1u] = '\0';
    if (g_t_app == 0) g_t_app = osal_time_us() - g_t0;
    tr("LAYER L5 APP", "ctx 订阅回调收到 SENSOR_SAMPLE name=%s value=%.2f reason=%u",
       e->name, (double)e->value, (unsigned)e->reason);
}

static int up_create(fnd_app_ctx_t *ctx)
{
    g_create_calls++;
    tr("LAYER L4 APP", "app.chain_up on_create：ctx 订阅 FND_TOPIC_SENSOR_SAMPLE");
    return fnd_app_ctx_subscribe(ctx, FND_TOPIC_SENSOR_SAMPLE, on_sensor_event, NULL);
}

static int up_start(fnd_app_ctx_t *ctx)
{
    (void)ctx;
    g_start_calls++;
    tr("LAYER L4 APP", "app.chain_up on_start");
    return FND_OK;
}

static void up_stop(fnd_app_ctx_t *ctx)
{
    (void)ctx;
    g_stop_calls++;
    tr("LAYER L4 APP", "app.chain_up on_stop");
}

static void up_destroy(fnd_app_ctx_t *ctx)
{
    (void)ctx;
    g_destroy_calls++;
    tr("LAYER L4 APP", "app.chain_up on_destroy（随后由 ctx 释放钩子自动退订）");
}

static const fnd_app_ops_t g_up_ops = { up_create, up_start, up_stop, up_destroy };
static const fnd_app_desc_t g_up_desc = {
    .name = "app.chain_up", .ops = &g_up_ops, .requires = NULL,
    .stack_bytes = 0u, .priority = 5u,
};

static void reset_env(void)
{
    sensor_reset();
    fnd_devmgr_reset();
    hdf_registry_reset();
    fnd_event_reset();
    fnd_app_reset();
    g_mock_reads = 0;
    g_mock_value = 20.0f;
    g_t_drv = g_t_sens = g_t_app = 0;
    g_sensor_hits = 0;
    g_sensor_value = 0.0f;
    g_sensor_reason = 0;
    g_app_hits = 0;
    g_app_bad = 0;
    g_app_value = 0.0f;
    g_app_reason = 0;
    memset(g_app_name, 0, sizeof(g_app_name));
    g_create_calls = g_start_calls = g_stop_calls = g_destroy_calls = 0;
}

int main(void)
{
    g_t0 = osal_time_us();
    printf("=== 上行回传链路测试（Lower → Upper）===\n");
    fflush(stdout);
    reset_env();

    /* ── STEP 1：底层 mock HDF sensor 设备 ── */
    step_begin("准备底层 mock HDF sensor 设备（driver/device 注册 + probe）");
    int rc = hdf_driver_register(&g_mock_driver);
    int rc2 = (rc == HDF_OK) ? hdf_device_register(&g_mock_desc) : rc;
    int rc3 = (rc2 == HDF_OK) ? hdf_device_probe(&g_mock_desc) : rc2;
    int has = (rc3 == HDF_OK) ? fnd_devmgr_has_role("chain.sensor") : 0;
    tr("CHECK", "driver_register=%d device_register=%d probe=%d has_role=%d",
       rc, rc2, rc3, has);
    step_check(rc3 == HDF_OK && has == 1,
               "HDF 设备 probe 成功且角色 chain.sensor 可解析");
    if (rc3 != HDF_OK || has != 1) return 1;

    /* ── STEP 2：sensor 子系统注册（周期采样 50 ms + 上阈值 30）── */
    step_begin("Foundation sensor 注册（50 ms 周期采样）+ sensor_subscribe 回调");
    rc = sensor_register("up.temp", "chain.sensor", 50u, 0.0f, 0.0f, 30.0f);
    int rc_sub = (rc == FND_OK) ? sensor_subscribe("up.temp", on_sensor_cb, NULL) : rc;
    tr("CHECK", "sensor_register=%d subscribe=%d devmgr_cached=%u",
       rc, rc_sub, (unsigned)fnd_devmgr_cached());
    step_check(rc == FND_OK && rc_sub == FND_OK && fnd_devmgr_cached() >= 1u,
               "周期采样传感器注册成功，sensor 回调与 devmgr 句柄就位");
    if (rc != FND_OK || rc_sub != FND_OK) return 1;

    /* ── STEP 3：注册框架 App（on_create 用 ctx 带归属订阅）── */
    step_begin("注册业务 App app.chain_up（fnd_app + framework ctx 订阅）");
    rc = fnd_app_register(&g_up_desc);
    tr("CHECK", "fnd_app_register=%d app_count=%u", rc, (unsigned)fnd_app_count());
    step_check(rc == FND_OK && fnd_app_count() == 1u, "App 描述符登记成功");
    if (rc != FND_OK) return 1;

    /* ── STEP 4：launcher 按 priority 拉起 App ── */
    step_begin("launcher_start_all 拉起 App（on_create 订阅 → RUNNING）");
    rc = launcher_start_all();
    launcher_state_t lst = LAUNCHER_STOPPED;
    int st_rc = launcher_app_state("app.chain_up", &lst);
    uint32_t subs = fnd_event_subscriber_count();
    tr("CHECK", "launcher_start_all=%d state=%s create=%d start=%d event_subs=%u",
       rc, launcher_state_name(lst), g_create_calls, g_start_calls, (unsigned)subs);
    step_check(rc == FND_OK && st_rc == FND_OK && lst == LAUNCHER_RUNNING &&
               g_create_calls == 1 && g_start_calls == 1 && subs == 1u,
               "App RUNNING，ctx 已登记 1 条事件订阅");
    if (rc != FND_OK || lst != LAUNCHER_RUNNING || subs != 1u) return 1;

    /* ── STEP 5：下层数据变化 → 周期采样 → 事件上传到 App ── */
    step_begin("下层设备值 20→35（越上阈 30），等待周期采样经事件总线上传 App");
    g_mock_value = 35.0f;
    uint64_t t_wait0 = osal_time_us();
    for (int i = 0; i < 1500 && g_app_hits == 0; i++)
        (void)osal_thread_sleep_us(1000, NULL);
    uint64_t wait_ms = (osal_time_us() - t_wait0) / 1000ull;
    tr("CHECK", "等待 %llu ms 后：driver_reads=%d sensor_notify=%d app_hits=%d bad=%d",
       (unsigned long long)wait_ms, g_mock_reads, g_sensor_hits, g_app_hits, g_app_bad);
    step_check(g_mock_reads >= 1 && g_sensor_hits >= 1 && g_app_hits >= 1,
               "底层读→sensor 通知→App 回调全链路到达");
    if (g_app_hits == 0) return 1;

    /* ── STEP 6：核对层序时间戳与载荷 ── */
    step_begin("核对上行层序（T_driver ≤ T_sensor ≤ T_app）与事件载荷");
    int order_ok = (g_t_drv > 0 && g_t_sens > 0 && g_t_app > 0 &&
                    g_t_drv <= g_t_sens && g_t_sens <= g_t_app);
    int payload_ok = (g_app_bad == 0 &&
                      strcmp(g_app_name, "up.temp") == 0 &&
                      g_app_value > 34.9f && g_app_value < 35.1f &&
                      (g_app_reason & SENSOR_EVT_HIGH) != 0 &&
                      g_sensor_hits >= 1 && g_sensor_reason == g_app_reason &&
                      g_sensor_value > 34.9f);
    tr("CHECK", "T_drv=%llu us T_sensor=%llu us T_app=%llu us order_ok=%d",
       (unsigned long long)g_t_drv, (unsigned long long)g_t_sens,
       (unsigned long long)g_t_app, order_ok);
    tr("CHECK", "payload name=%s value=%.2f reason=0x%02X",
       g_app_name, (double)g_app_value, (unsigned)g_app_reason);
    step_check(order_ok && payload_ok,
               "时间戳顺序正确，sensor_event_t(name/value/HIGH) 原样送达 App");
    int event_ok = order_ok && payload_ok;

    /* ── STEP 7：停止 App / destroy 自动退订，确认不再回传 ── */
    step_begin("停止并销毁 App（ctx 自动退订），停底层 timer 后发事件验证不再回调");
    launcher_stop_all();
    fnd_app_destroy_all();
    sensor_reset();                 /* 停掉 timer，避免测试尾部还有真实事件干扰 */
    uint32_t subs_after = fnd_event_subscriber_count();
    int hits_before = g_app_hits;

    sensor_event_t fake;
    memset(&fake, 0, sizeof(fake));
    memcpy(fake.name, "fake", 5);
    fake.value = 999.0f;
    fake.reason = SENSOR_EVT_HIGH;
    int pub_rc = fnd_event_publish(FND_TOPIC_SENSOR_SAMPLE, &fake, sizeof(fake), 0u);
    for (int i = 0; i < 50; i++) (void)osal_thread_sleep_us(1000, NULL);

    tr("CHECK", "stop=%d destroy=%d subs_after=%u publish_rc=%d hits=%d→%d",
       g_stop_calls, g_destroy_calls, (unsigned)subs_after, pub_rc,
       hits_before, g_app_hits);
    step_check(g_stop_calls == 1 && g_destroy_calls == 1 && subs_after == 0u &&
               pub_rc == FND_OK && g_app_hits == hits_before,
               "App stop/destroy 完成，ctx 订阅数归零，销毁后事件不再回调（A4）");
    int unsub_ok = (g_stop_calls == 1 && g_destroy_calls == 1 && subs_after == 0u &&
                    pub_rc == FND_OK && g_app_hits == hits_before);

    fnd_devmgr_reset();
    hdf_registry_reset();

    printf("\n─────────────────────────────\n");
    printf("[UP] 结果：PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    fflush(stdout);
    return (g_fail == 0 && event_ok && unsub_ok) ? 0 : 1;
}
