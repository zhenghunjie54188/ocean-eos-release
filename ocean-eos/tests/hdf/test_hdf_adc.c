/*
 * test_hdf_adc.c —— ADC 控制器验证（V0.2 / W1，D-V2-4）
 *
 * 后端 A（真实后端）：host_adc_ll 的码值寄存器，验证"码值 → mV"整条换算链。
 * 后端 B（故障注入）：断言错误向上透传，不返回一个"看起来正常"的 0 mV。
 *
 * 为什么 0 mV 比错误码更危险：
 *   上层看到 0 mV 会当成"传感器输出为零"照常处理；看到错误码才会走降级路径。
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hdf_internal.h"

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

static const hdf_adc_cfg_t g_cfg = {
    .channel = 0u, .resolution = 12u, .vref_mv = 3300u,
};

static const hdf_device_desc_t g_desc = {
    .path = "/dev/adc0", .driver = "adc", .role = "adc.vbat",
    .init_level = HDF_INIT_CONTROLLER, .config = &g_cfg,
};

static int prepare(void)
{
    hdf_registry_reset();
    hdf_bus_reset();
    hdf_host_adc_reset();
    (void)hdf_bring_host_adc();

    int rc = hdf_driver_register(&hdf_driver_adc);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc)) != HDF_OK) return rc;
    return hdf_init();
}

static const adc_ops_t *adc_ops(void)
{
    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    if (dev == NULL) return NULL;
    const adc_ops_t *a = HDF_SERVICE_GET(dev, HDF_IFACE_ADC, 1, 1, adc_ops_t);
    (void)hdf_device_put(dev);
    return a;
}

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_bringup(void)
{
    t_begin("T1 上电与能力位");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    CHECK(dev != NULL, "角色未找到");
    CHECK(strcmp(dev->service_type, HDF_IFACE_ADC) == 0, "服务类型应为 adc");
    CHECK(hdf_device_caps(dev) & HDF_ADC_CAP_CONT, "未声明连续转换能力");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_raw_and_mv(void)
{
    t_begin("T2 码值 → mV 换算");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const adc_ops_t *a = adc_ops();
    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    CHECK(a != NULL && dev != NULL, "取设备/ops 失败");

    hdf_host_adc_set_raw(0u, 2048u);

    uint16_t raw = 0;
    CHECK(a->read_raw(dev, 0u, &raw) == HDF_OK, "读原始值失败");
    CHECK(raw == 2048u, "原始值不对：%u", raw);

    uint32_t mv = 0;
    CHECK(a->read_mv(dev, 0u, &mv) == HDF_OK, "读 mV 失败");
    /* 2048 * 3300 / 4095 = 1650.5… → 1650 */
    CHECK(mv >= 1649u && mv <= 1652u, "mV 换算不对：%u（期望约 1650）", (unsigned)mv);
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_resolution_mask(void)
{
    t_begin("T3 超出分辨率的位被截断");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const adc_ops_t *a = adc_ops();
    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    CHECK(a != NULL && dev != NULL, "取设备/ops 失败");

    hdf_host_adc_set_raw(0u, 0xFFFFu);
    uint16_t raw = 0;
    CHECK(a->read_raw(dev, 0u, &raw) == HDF_OK, "读失败");
    CHECK(raw == 4095u, "12 位应截断到 4095，实为 %u", raw);
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_reconfigure(void)
{
    t_begin("T4 改分辨率后换算同步（A3）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const adc_ops_t *a = adc_ops();
    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    CHECK(a != NULL && dev != NULL, "取设备/ops 失败");

    hdf_host_adc_set_raw(0u, 200u);
    CHECK(a->config(dev, 0u, 8u) == HDF_OK, "改 8 位失败");

    uint32_t mv = 0;
    CHECK(a->read_mv(dev, 0u, &mv) == HDF_OK, "读 mV 失败");
    /* 200 * 3300 / 255 = 2588 */
    CHECK(mv >= 2586u && mv <= 2590u, "8 位换算不对：%u（期望约 2588）", (unsigned)mv);
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_channel_guard(void)
{
    t_begin("T5 通道与分辨率边界");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const adc_ops_t *a = adc_ops();
    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    CHECK(a != NULL && dev != NULL, "取设备/ops 失败");

    uint16_t raw = 0;
    CHECK(a->read_raw(dev, 20u, &raw) == HDF_E_INVAL, "越界通道未拦住");
    CHECK(a->config(dev, 0u, 7u) == HDF_E_INVAL, "分辨率 7 未拦住");
    CHECK(a->config(dev, 0u, 17u) == HDF_E_INVAL, "分辨率 17 未拦住");
    CHECK(a->read_raw(dev, 0u, NULL) == HDF_E_INVAL, "NULL 输出未拦住");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_fail_no_zero(void)
{
    t_begin("T6 读失败不返回 0 mV");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const adc_ops_t *a = adc_ops();
    hdf_device_t dev = hdf_device_get_role("adc.vbat");
    CHECK(a != NULL && dev != NULL, "取设备/ops 失败");

    hdf_host_adc_set_raw(0u, 1000u);
    hdf_host_adc_fail_next(1);

    uint32_t mv = 0xDEADBEEFu;
    CHECK(a->read_mv(dev, 0u, &mv) == HDF_E_IO, "注入失败未透传");
    CHECK(mv == 0xDEADBEEFu, "失败时竟然写回了值（%u）", (unsigned)mv);
    (void)hdf_device_put(dev);

    t_pass();
}

int main(void)
{
    printf("=== ADC 控制器验证（6 类外设之一）===\n");
    printf("边界：无硬件，仅码值链路验证；采样精度/串扰需上板（V0.3）\n\n");

    test_bringup();
    test_raw_and_mv();
    test_resolution_mask();
    test_reconfigure();
    test_channel_guard();
    test_fail_no_zero();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
