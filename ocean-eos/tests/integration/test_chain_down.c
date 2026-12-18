/*
 * test_chain_down.c —— 下行调用链路集成测试（上层 → 底层，逐层留痕）
 *
 * 链路（每一层都有 LAYER 痕迹，按时间顺序串起来）：
 *   L5 App(测试 main)
 *     └─ want_send("chain.read")                    [framework/want]
 *          └─ handler → svc_get(chain.svc)          [framework/svc]
 *               └─ samgr_get / 接口表                [foundation/samgr]
 *                    └─ chain_read → sensor_refresh/sensor_get [foundation/sensor]
 *                         └─ fnd_devmgr_get_role / fnd_sensor_read [foundation/devmgr+devio]
 *                              └─ hdf_service_check → sensor_ops->read [driver/HDF]
 *                                   └─ mock sensor 器件（最底层）
 *
 * 判据：层序必须为 W(handler)→S(svc)→F(sensor)→H(driver)，且值原路返回。
 * 仅 native 运行（HDF mock 设备在进程内注册）。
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
#include "svc.h"
#include "want.h"

#include "driver_framework.h"

static uint64_t g_t0;
static int g_pass, g_fail;
static int g_step;
static const int g_total = 7;

static char g_layers[32];
static int  g_layer_n;

static void tr(const char *tag, const char *fmt, ...)
{
    printf("[DOWN][t=%6llu us] %-14s ", (unsigned long long)(osal_time_us() - g_t0), tag);
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static void layer(char c)
{
    if (g_layer_n < (int)sizeof(g_layers) - 1) {
        g_layers[g_layer_n++] = c;
        g_layers[g_layer_n] = '\0';
    }
}

static void step_begin(const char *name)
{
    g_step++;
    printf("\n[DOWN][STEP %d/%d] %s ... 开始\n", g_step, g_total, name);
    fflush(stdout);
}

static void step_check(int ok, const char *detail)
{
    if (ok) {
        g_pass++;
        printf("[DOWN][STEP %d/%d] PASS  %s\n", g_step, g_total, detail);
    } else {
        g_fail++;
        printf("[DOWN][STEP %d/%d] FAIL  %s\n", g_step, g_total, detail);
    }
    fflush(stdout);
}

/* ─────────────────── 最底层：mock sensor 器件（HDF ops）─────────────────── */

static volatile float g_mock_value = 25.5f;
static int g_mock_reads;

static int mock_read(hdf_device_t dev, float *temp_c, float *rh)
{
    (void)dev;
    g_mock_reads++;
    layer('H');
    tr("LAYER L1 DRV", "HDF sensor_ops->read 被调用 #%d value=%.2f",
       g_mock_reads, (double)g_mock_value);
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
    .name = "chain_sensor_drv", .bind = mock_bind, .init = NULL, .release = NULL,
};

static const hdf_device_desc_t g_mock_desc = {
    .path = "/dev/mock/chain_sensor", .driver = "chain_sensor_drv",
    .role = "chain.sensor", .init_level = HDF_INIT_DEVICE,
};

/* ─────────────────── 中间层：业务服务接口 + want handler ─────────────────── */

typedef struct {
    int (*read)(const char *name, float *value, uint32_t *age_ms);
} chain_ops_t;

typedef struct {
    float    value;
    uint32_t age_ms;
    int      calls;
    int      err;
} down_result_t;

static down_result_t g_result;

static int chain_read(const char *name, float *value, uint32_t *age_ms)
{
    layer('F');
    tr("LAYER L3 FOUND", "sensor_refresh(%s) → sensor_get()（devmgr/devio→HDF）", name);
    int rc = sensor_refresh(name);
    if (rc != FND_OK) {
        tr("LAYER L3 FOUND", "sensor_refresh 返回 %d", rc);
        return rc;
    }
    return sensor_get(name, value, age_ms);
}

static const chain_ops_t g_chain_ops = { chain_read };

static int on_chain_want(const want_t *w, void *ctx)
{
    down_result_t *r = (down_result_t *)ctx;
    r->calls++;

    layer('W');
    tr("LAYER L4 WANT", "want handler 进入 action=%s param_len=%u",
       w->action, (unsigned)w->param_len);

    if (w->param == NULL) { r->err = FND_E_INVAL; return FND_E_INVAL; }
    const char *name = (const char *)w->param;

    const void *iface = NULL;
    int rc = svc_get((samgr_id_t)0x0F10u, "chain_iface", 0x01u, &iface);
    if (rc != FND_OK || iface == NULL) {
        r->err = (rc != FND_OK) ? rc : FND_E_NOOPS;
        tr("LAYER L3 SVC", "svc_get 失败 rc=%d iface=%p", rc, iface);
        return r->err;
    }
    layer('S');
    tr("LAYER L3 SVC", "svc_get(chain.svc) 成功 iface=%p → 调用 ops->read", iface);

    const chain_ops_t *ops = (const chain_ops_t *)iface;
    rc = ops->read(name, &r->value, &r->age_ms);
    tr("LAYER L4 WANT", "want handler 退出 rc=%d value=%.2f age=%u ms",
       rc, (double)r->value, (unsigned)r->age_ms);
    return rc;
}

static void reset_env(void)
{
    sensor_reset();
    fnd_devmgr_reset();
    hdf_registry_reset();
    svc_reset();
    want_reset();
    memset(&g_result, 0, sizeof(g_result));
    memset(g_layers, 0, sizeof(g_layers));
    g_layer_n = 0;
    g_mock_reads = 0;
    g_mock_value = 25.5f;
}

int main(void)
{
    g_t0 = osal_time_us();
    printf("=== 下行调用链路测试（Upper → Lower）===\n");
    fflush(stdout);
    reset_env();

    /* ── STEP 1：底层 mock HDF sensor 设备 ── */
    step_begin("准备底层 mock HDF sensor 设备（driver/device 注册 + probe）");
    tr("SETUP", "hdf_registry_reset / 注册 driver=chain_sensor_drv device=chain.sensor");
    int rc = hdf_driver_register(&g_mock_driver);
    int rc2 = (rc == HDF_OK) ? hdf_device_register(&g_mock_desc) : rc;
    int rc3 = (rc2 == HDF_OK) ? hdf_device_probe(&g_mock_desc) : rc2;
    int has = (rc3 == HDF_OK) ? fnd_devmgr_has_role("chain.sensor") : 0;
    tr("CHECK", "driver_register=%d device_register=%d probe=%d has_role=%d",
       rc, rc2, rc3, has);
    step_check(rc3 == HDF_OK && has == 1,
               "HDF 设备 probe 成功且角色 chain.sensor 可解析");
    if (rc3 != HDF_OK || has != 1) return 1;

    /* ── STEP 2：Foundation sensor 注册（走 devmgr 角色绑定）── */
    step_begin("Foundation sensor 注册（fnd_devmgr_get_role → HDF 设备绑定）");
    rc = sensor_register("chain.temp", "chain.sensor", 0u, 0.0f, 0.0f, 100.0f);
    tr("CHECK", "sensor_register rc=%d devmgr_cached=%u",
       rc, (unsigned)fnd_devmgr_cached());
    step_check(rc == FND_OK && fnd_devmgr_cached() >= 1u,
               "sensor_register 成功并占用 devmgr 角色句柄");
    if (rc != FND_OK) return 1;

    /* ── STEP 3：真实 sensor 服务登记 + 框架 svc 接口校验 ── */
    step_begin("SAMGR 注册 sensor 服务（SA_ID_SENSOR），并用 svc 取到接口");
    rc = sensor_register_svc();
    samgr_state_t st = samgr_state(SA_ID_SENSOR);
    const void *sp = NULL;
    rc2 = svc_get(SA_ID_SENSOR, "sensor_iface", 0u, &sp);
    tr("CHECK", "sensor_register_svc=%d samgr_state=%d svc_get=%d iface=%p",
       rc, (int)st, rc2, sp);
    step_check(rc == FND_OK && st == SAMGR_READY && rc2 == FND_OK && sp != NULL,
               "真实 sensor 服务 READY 且可经 framework/svc 取到");
    if (rc != FND_OK || rc2 != FND_OK || sp == NULL) return 1;

    /* ── STEP 4：登记承载下行调用的业务服务接口 ── */
    step_begin("SAMGR 注册 chain.svc（iface_type=chain_iface / caps=0x01）");
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = (samgr_id_t)0x0F10u;
    d.name       = "chain.svc";
    d.iface_type = "chain_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_READY;
    d.flags      = 0u;
    d.iface      = &g_chain_ops;
    d.caps       = 0x01u;
    rc = samgr_register_ready(&d);
    tr("CHECK", "samgr_register_ready rc=%d state=%d", rc, (int)samgr_state(d.id));
    step_check(rc == FND_OK && samgr_state(d.id) == SAMGR_READY,
               "chain.svc 注册为 READY");
    if (rc != FND_OK) return 1;

    /* ── STEP 5：注册框架 want 路由（上层统一入口）── */
    step_begin("注册框架 want 路由 chain.read → on_chain_want");
    rc = want_register("chain.read", on_chain_want, &g_result);
    tr("CHECK", "want_register rc=%d want_count=%u", rc, (unsigned)want_count());
    step_check(rc == FND_OK && want_count() == 1u, "want 路由注册成功");
    if (rc != FND_OK) return 1;

    /* ── STEP 6：上层（App 角色）发起下行调用 ── */
    step_begin("上层（App 角色）want_send(\"chain.read\") 发起下行调用");
    want_t w;
    memset(&w, 0, sizeof(w));
    w.action    = "chain.read";
    w.param     = "chain.temp";
    w.param_len = (uint16_t)(strlen("chain.temp") + 1u);
    rc = want_send(&w);
    tr("CHECK", "want_send rc=%d handler_calls=%d value=%.2f age=%u ms",
       rc, g_result.calls, (double)g_result.value, (unsigned)g_result.age_ms);
    step_check(rc == FND_OK && g_result.calls == 1 && g_result.err == 0,
               "want_send 原路返回 FND_OK，handler 仅进入一次");
    if (rc != FND_OK) return 1;

    /* ── STEP 7：逐层留痕核对（层序 + 数值 + 缓存）── */
    step_begin("核对下行链路层序/数值/接口缓存（每层痕迹已输出）");
    int value_ok = (g_result.value > 25.4f && g_result.value < 25.6f);
    int order_ok = (strcmp(g_layers, "WSFH") == 0);
    tr("CHECK", "layers=\"%s\"（期望 WSFH） mock_reads=%d svc_cache=%u value=%.2f",
       g_layers, g_mock_reads, (unsigned)svc_count(), (double)g_result.value);
    step_check(value_ok && order_ok && g_mock_reads == 1 && svc_count() == 2u,
               "层序 W→S→F→H 正确，值 25.50 回到上层，HDF 仅读 1 次，svc 缓存 2 项");
    int ok = value_ok && order_ok && g_mock_reads == 1 && svc_count() == 2u;

    /* 清理：停止底层设备句柄（不参与判据） */
    sensor_reset();
    fnd_devmgr_reset();
    hdf_registry_reset();
    svc_reset();
    want_reset();

    printf("\n─────────────────────────────\n");
    printf("[DOWN] 结果：PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    fflush(stdout);
    return (g_fail == 0 && ok) ? 0 : 1;
}
