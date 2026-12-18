/*
 * test_sensor.c —— 传感器子系统（V0.8 / V8-11）
 *
 * 覆盖：设备缺失注册失败（NODEV，不拖垮启动）· 注册→采样→get ·
 *       跨阈值只通知一次 · delta 变化通知 · 事件总线通知 · dump / 参数校验
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "kal.h"
#include "fnd_err.h"
#include "fnd_devmgr.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#include "driver_framework.h"
#include "sensor.h"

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

/* ── mock 传感器设备 ── */
static float g_mock_value = 20.0f;
static int   g_mock_read_fail;

static int mock_read(hdf_device_t dev, float *temp_c, float *rh)
{
    (void)dev;
    if (g_mock_read_fail) return HDF_E_IO;
    if (temp_c != NULL) *temp_c = g_mock_value;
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
    .name = "mock_sensor", .bind = mock_bind, .init = NULL, .release = NULL,
};

static const hdf_device_desc_t g_mock_desc = {
    .path = "/dev/mock/sensor", .driver = "mock_sensor",
    .role = "sensor.mock", .init_level = HDF_INIT_DEVICE,
};

static int setup_device(int present)
{
    sensor_reset();
    fnd_devmgr_reset();
    hdf_registry_reset();
    g_mock_value = 20.0f;
    g_mock_read_fail = 0;
    if (!present) return 0;
    if (hdf_driver_register(&g_mock_driver) != HDF_OK) return -1;
    if (hdf_device_register(&g_mock_desc) != HDF_OK) return -2;
    if (hdf_device_probe(&g_mock_desc) != HDF_OK) return -3;
    return 0;
}

/* ── 通知计数 ── */
static int      g_cb_hits;
static uint32_t g_last_reason;
static float    g_last_val;
static int      g_evt_hits;

static void on_sensor(const char *name, float value, uint8_t reason, void *arg)
{
    (void)name; (void)arg;
    g_cb_hits++;
    g_last_reason = reason;
    g_last_val = value;
}

static void on_event(fnd_topic_t topic, const void *data, size_t len, void *arg)
{
    (void)topic; (void)arg;
    if (len == sizeof(sensor_event_t) && data != NULL) g_evt_hits++;
}

/* ═════════════ S1 设备缺失不拖垮启动 ═════════════ */

static void test_missing_device(void)
{
    t_begin("S1 设备缺失 → 注册失败但不拖垮启动");

    CHECK(setup_device(0) == 0, "setup 失败");
    CHECK(sensor_register("temp", "no.such.role", 0, 0.0f, 0.0f, 30.0f) == FND_E_NODEV,
          "角色缺失应返回 FND_E_NODEV");
    CHECK(sensor_register(NULL, "sensor.mock", 0, 0, 0, 0) == FND_E_INVAL, "name NULL 应 INVAL");
    CHECK(sensor_register("temp", NULL, 0, 0, 0, 0) == FND_E_INVAL, "role NULL 应 INVAL");
    CHECK(sensor_refresh("temp") == FND_E_NODEV, "未注册 refresh 应 NODEV");
    float v;
    CHECK(sensor_get("temp", &v, NULL) == FND_E_NODEV, "未注册 get 应 NODEV");

    t_pass();
}

/* ═════════════ S2 注册 → 采样 → get ═════════════ */

static void test_register_sample_get(void)
{
    t_begin("S2 注册 → 采样 → get 读到值");

    CHECK(setup_device(1) == 0, "setup 失败");

    CHECK(sensor_register("temp", "sensor.mock", 0, 0.0f, 0.0f, 30.0f) == FND_OK,
          "注册失败");
    CHECK(sensor_register("temp", "sensor.mock", 0, 0.0f, 0.0f, 30.0f) == FND_E_STATE,
          "重名应 E_STATE");

    float v = 0.0f;
    uint32_t age = 0;
    CHECK(sensor_get("temp", &v, &age) == FND_E_STATE, "尚未采样应 E_STATE");

    g_mock_value = 24.5f;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(sensor_get("temp", &v, &age) == FND_OK, "get 失败");
    CHECK(v > 24.4f && v < 24.6f, "值不对：%.2f", (double)v);
    CHECK(age < 1000u, "age 不合理：%u", (unsigned)age);

    /* 读设备失败 → refresh 返回 STATE，不覆盖旧值 */
    g_mock_read_fail = 1;
    CHECK(sensor_refresh("temp") == FND_E_STATE, "读失败应返回 E_STATE");
    g_mock_read_fail = 0;
    CHECK(sensor_get("temp", &v, NULL) == FND_OK && v > 24.4f, "失败不应覆盖旧值");

    char buf[128];
    CHECK(sensor_dump(buf, 4) == 0u, "cap 不足应返回 0");
    CHECK(sensor_dump(buf, sizeof(buf)) > 0u, "dump 失败");
    CHECK(strstr(buf, "temp value=") != NULL, "dump 内容不对：%s", buf);

    t_pass();
}

/* ═════════════ S3 跨阈值只通知一次 ═════════════ */

static void test_threshold_once(void)
{
    t_begin("S3 跨阈值触发一次通知（不重复报）");

    CHECK(setup_device(1) == 0, "setup 失败");
    CHECK(sensor_register("temp", "sensor.mock", 0, 0.0f, 0.0f, 30.0f) == FND_OK,
          "注册失败");
    CHECK(sensor_subscribe("temp", on_sensor, NULL) == FND_OK, "订阅失败");
    CHECK(sensor_subscribe("temp", NULL, NULL) == FND_E_INVAL, "cb NULL 应 INVAL");

    fnd_event_reset();
    CHECK(fnd_event_subscribe(FND_TOPIC_SENSOR_SAMPLE, on_event, NULL) == FND_OK,
          "事件订阅失败");

    g_cb_hits = 0;
    g_evt_hits = 0;
    g_last_reason = 0;

    /* 正常区间：不通知 */
    g_mock_value = 20.0f;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 0, "正常区间不该通知（hits=%d）", g_cb_hits);

    /* 越过上阈 30：通知一次（HIGH） */
    g_mock_value = 35.0f;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 1, "跨上阈应通知一次（hits=%d）", g_cb_hits);
    CHECK((g_last_reason & SENSOR_EVT_HIGH) != 0, "reason 应含 HIGH（%u）",
          (unsigned)g_last_reason);

    /* 持续高于阈值：不重复通知 */
    g_mock_value = 40.0f;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 1, "仍在阈值上方不该再通知（hits=%d）", g_cb_hits);

    /* 回到区间内 → 状态复位，再次越过 → 再通知一次 */
    g_mock_value = 25.0f;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 1, "回到区间不该通知（hits=%d）", g_cb_hits);
    g_mock_value = 31.0f;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 2, "再次越阈应再通知一次（hits=%d）", g_cb_hits);

    /* 事件总线也应收到 sensor_event_t（异步） */
    for (int i = 0; i < 300 && g_evt_hits == 0; i++) wait_ms(1);
    CHECK(g_evt_hits >= 1, "事件总线未收到 SENSOR_SAMPLE 通知");

    /* 下阈 */
    g_mock_value = -5.0f;
    g_last_reason = 0;
    CHECK(sensor_refresh("temp") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 3 && (g_last_reason & SENSOR_EVT_LOW) != 0,
          "下阈应触发 LOW 通知（hits=%d reason=%u）", g_cb_hits, (unsigned)g_last_reason);

    t_pass();
}

/* ═════════════ S4 delta 变化通知 ═════════════ */

static void test_delta_notify(void)
{
    t_begin("S4 变化量 >= delta 触发通知");

    CHECK(setup_device(1) == 0, "setup 失败");
    CHECK(sensor_register("d", "sensor.mock", 0, 2.0f, 0.0f, 100.0f) == FND_OK,
          "注册失败");
    CHECK(sensor_subscribe("d", on_sensor, NULL) == FND_OK, "订阅失败");
    g_cb_hits = 0;

    g_mock_value = 20.0f;
    CHECK(sensor_refresh("d") == FND_OK, "refresh 失败");
    g_mock_value = 21.0f;                          /* 变化 1.0 < 2.0 */
    CHECK(sensor_refresh("d") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 0, "变化不足 delta 不该通知（hits=%d）", g_cb_hits);

    g_mock_value = 23.0f;                          /* 变化 2.0 >= 2.0 */
    CHECK(sensor_refresh("d") == FND_OK, "refresh 失败");
    CHECK(g_cb_hits == 1 && (g_last_reason & SENSOR_EVT_DELTA) != 0,
          "变化 >= delta 应通知 DELTA（hits=%d reason=%u）",
          g_cb_hits, (unsigned)g_last_reason);

    t_pass();
}

int main(void)
{
    printf("=== sensor 传感器子系统（V0.8）===\n");

    test_missing_device();
    test_register_sample_get();
    test_threshold_once();
    test_delta_notify();

    sensor_reset();
    fnd_devmgr_reset();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
