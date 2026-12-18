/*
 * test_hdf_pwm.c —— PWM 控制器验证（V0.2 / W1，D-V2-4）
 *
 * 后端 A（真实后端）：host_pwm_ll 的寄存器镜像，断言"设定值真的下发"。
 * 后端 B（故障注入）：断言失败时缓存不被污染——否则下次 freq=0 沿用会用到脏值。
 *
 * 边界（R4）：无硬件，本用例**不能**证明波形、死区、互补输出正确。
 * 交付报告与 12 号文档都标注"仅 mock 验证"，上板复核列 V0.3。
 */

#include <stdarg.h>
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

static const hdf_pwm_cfg_t g_cfg = {
    .channel = 0u, .freq_hz = 1000u, .duty_permille = 0u,
};

static const hdf_device_desc_t g_desc = {
    .path = "/dev/pwm0", .driver = "pwm", .role = "pwm.motor",
    .init_level = HDF_INIT_CONTROLLER, .config = &g_cfg,
};

static int prepare(void)
{
    hdf_registry_reset();
    hdf_bus_reset();
    hdf_host_pwm_reset();
    (void)hdf_bring_host_pwm();

    int rc = hdf_driver_register(&hdf_driver_pwm);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc)) != HDF_OK) return rc;
    return hdf_init();
}

static const pwm_ops_t *pwm_ops(void)
{
    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    if (dev == NULL) return NULL;
    const pwm_ops_t *p = HDF_SERVICE_GET(dev, HDF_IFACE_PWM, 1, 1, pwm_ops_t);
    (void)hdf_device_put(dev);
    return p;
}

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_bringup(void)
{
    t_begin("T1 上电与能力位");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    CHECK(dev != NULL, "角色未找到");
    CHECK(strcmp(dev->service_type, HDF_IFACE_PWM) == 0, "服务类型应为 pwm");
    CHECK(hdf_device_caps(dev) & HDF_PWM_CAP_INVERT, "未声明反相能力");
    CHECK(hdf_host_pwm_freq(0) == 1000u, "初始频率未下发（%u）",
          (unsigned)hdf_host_pwm_freq(0));
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_set_and_enable(void)
{
    t_begin("T2 频率/占空比/使能下发");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const pwm_ops_t *p = pwm_ops();
    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    CHECK(p != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(p->set(dev, 2000u, 250u) == HDF_OK, "设置失败");
    CHECK(hdf_host_pwm_freq(0) == 2000u, "频率未下发（%u）", (unsigned)hdf_host_pwm_freq(0));
    CHECK(hdf_host_pwm_duty(0) == 250u, "占空比未下发（%u）", hdf_host_pwm_duty(0));

    CHECK(p->enable(dev, 1) == HDF_OK, "使能失败");
    CHECK(hdf_host_pwm_enabled(0) == 1u, "使能位未下发");

    CHECK(p->enable(dev, 0) == HDF_OK, "关闭失败");
    CHECK(hdf_host_pwm_enabled(0) == 0u, "关闭位未下发");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_duty_range(void)
{
    t_begin("T3 占空比越界不钳位（P1）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const pwm_ops_t *p = pwm_ops();
    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    CHECK(p != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(p->set(dev, 2000u, 500u) == HDF_OK, "前置设置失败");
    CHECK(p->set(dev, 2000u, 1001u) == HDF_E_INVAL, "1001 未拦住");
    CHECK(hdf_host_pwm_duty(0) == 500u, "越界后占空比被改动（违反不钳位）");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_freq_hold(void)
{
    t_begin("T4 freq=0 沿用当前频率（P2）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const pwm_ops_t *p = pwm_ops();
    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    CHECK(p != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(p->set(dev, 5000u, 100u) == HDF_OK, "设置失败");
    CHECK(p->set(dev, 0u, 400u) == HDF_OK, "只改占空比失败");
    CHECK(hdf_host_pwm_freq(0) == 5000u, "频率被清零了（违反 P2）");
    CHECK(hdf_host_pwm_duty(0) == 400u, "占空比未更新");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_polarity(void)
{
    t_begin("T5 反相（能力位允许时）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const pwm_ops_t *p = pwm_ops();
    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    CHECK(p != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(p->polarity(dev, 1) == HDF_OK, "反相失败");
    CHECK(hdf_host_pwm_inverted(0) == 1u, "反相位未下发");
    CHECK(p->polarity(dev, 0) == HDF_OK, "恢复失败");
    CHECK(hdf_host_pwm_inverted(0) == 0u, "反相位未恢复");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_fail_keeps_cache(void)
{
    t_begin("T6 下发失败不污染缓存（P3）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const pwm_ops_t *p = pwm_ops();
    hdf_device_t dev = hdf_device_get_role("pwm.motor");
    CHECK(p != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(p->set(dev, 4000u, 200u) == HDF_OK, "前置设置失败");

    hdf_host_pwm_fail_next(1);
    CHECK(p->set(dev, 8000u, 900u) == HDF_E_IO, "注入失败未返回 E_IO");

    /* 缓存若被污染成 8000，freq=0 就会用 8000；正确行为是仍用 4000 */
    CHECK(p->set(dev, 0u, 300u) == HDF_OK, "恢复设置失败");
    CHECK(hdf_host_pwm_freq(0) == 4000u, "缓存被失败的那次污染了");
    (void)hdf_device_put(dev);

    t_pass();
}

int main(void)
{
    printf("=== PWM 控制器验证（6 类外设之一）===\n");
    printf("边界：无硬件，仅寄存器镜像验证；波形/死区需上板（V0.3）\n\n");

    test_bringup();
    test_set_and_enable();
    test_duty_range();
    test_freq_hold();
    test_polarity();
    test_fail_keeps_cache();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
