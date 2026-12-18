/*
 * pwm_core.c —— PWM 控制器核心（V0.2 新增，D-V2-4；OS 无关、MCU 无关）
 *
 * 契约（12 号文档 §12.6）：
 *   P1 duty_permille 为千分比 0..1000。越界返回 HDF_E_INVAL，**不钳位**：
 *      钳位会让上层以为设置成功，实际输出与期望不符（电机控制里很致命）。
 *   P2 freq_hz = 0 表示"沿用当前频率"，只改占空比。关闭通道用 enable(0)，
 *      不要用 freq=0 —— 两者语义不同，混用会出现"关不掉"的假象。
 *   P3 频率占空比一次下发（锁内），避免上层看到"新频率 + 旧占空比"的中间态。
 *   P4 polarity 只在能力位声明 HDF_PWM_CAP_INVERT 时才允许，否则 E_UNSUP。
 *
 * 无硬件说明（R4）：本轮 pwm 只有 mock/host 后端验证，结论强度弱于 i2c；
 * 交付报告已标注"仅 mock 验证"，上板复核列 V0.3。
 */

#include <string.h>

#include "hdf_internal.h"

#define PWM_MAX_DEV      4u
#define PWM_DUTY_MAX     1000u
#define PWM_FREQ_MAX_HZ  1000000u

typedef struct {
    hdf_bus_t *bus;
    uint8_t    channel;
    uint32_t   freq_hz;
    uint16_t   duty;
    uint8_t    enabled;
    uint8_t    inverted;
} pwm_dev_t;

static pwm_dev_t g_pwm[PWM_MAX_DEV];

static const pwm_ll_ops_t *g_ll;
static void               *g_hw;

int hdf_pwm_set_ll(const pwm_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->init == NULL || ll->set == NULL || ll->enable == NULL)
        return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    return HDF_OK;
}

const pwm_ll_ops_t *hdf_pwm_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

static int pwm_map(int rc)
{
    switch (rc) {
    case HDF_OK:
    case HDF_E_TIMEOUT:
    case HDF_E_IO:
    case HDF_E_INVAL:
    case HDF_E_UNSUP:
    case HDF_E_BUSY:  return rc;
    default:          return HDF_E_IO;
    }
}

/* ─────────────────────────── ops ─────────────────────────── */

static int pwm_op_set(hdf_device_t dev, uint32_t freq_hz, uint16_t duty_permille)
{
    pwm_dev_t *p = (dev != NULL) ? (pwm_dev_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_INVAL;
    if (duty_permille > PWM_DUTY_MAX) return HDF_E_INVAL;          /* P1 */
    if (freq_hz > PWM_FREQ_MAX_HZ) return HDF_E_INVAL;

    uint32_t freq = (freq_hz == 0u) ? p->freq_hz : freq_hz;         /* P2 */
    if (freq == 0u) return HDF_E_INVAL;                            /* 从未设过频率 */

    int rc = hdf_bus_lock(p->bus, 10000u);
    if (rc != HDF_OK) return rc;

    rc = pwm_map(g_ll->set(g_hw, p->channel, freq, duty_permille));  /* P3 */
    if (rc == HDF_OK) {
        p->freq_hz = freq;
        p->duty    = duty_permille;
        p->bus->speed = freq;
        hdf_bus_on_xfer(p->bus, HDF_OK);
    } else {
        hdf_bus_on_xfer(p->bus, rc);
    }

    (void)hdf_bus_unlock(p->bus);
    return rc;
}

static int pwm_op_enable(hdf_device_t dev, uint8_t en)
{
    pwm_dev_t *p = (dev != NULL) ? (pwm_dev_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_INVAL;

    int rc = hdf_bus_lock(p->bus, 10000u);
    if (rc != HDF_OK) return rc;

    rc = pwm_map(g_ll->enable(g_hw, p->channel, (en != 0u) ? 1u : 0u));
    if (rc == HDF_OK) p->enabled = (en != 0u) ? 1u : 0u;
    hdf_bus_on_xfer(p->bus, rc);

    (void)hdf_bus_unlock(p->bus);
    return rc;
}

static int pwm_op_polarity(hdf_device_t dev, uint8_t invert)
{
    pwm_dev_t *p = (dev != NULL) ? (pwm_dev_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_INVAL;
    if (!(hdf_bus_caps(p->bus) & HDF_PWM_CAP_INVERT)) return HDF_E_UNSUP;   /* P4 */
    if (g_ll->polarity == NULL) return HDF_E_UNSUP;

    int rc = pwm_map(g_ll->polarity(g_hw, p->channel, (invert != 0u) ? 1u : 0u));
    if (rc == HDF_OK) p->inverted = (invert != 0u) ? 1u : 0u;
    return rc;
}

static const pwm_ops_t g_pwm_ops = {
    .set      = pwm_op_set,
    .enable   = pwm_op_enable,
    .polarity = pwm_op_polarity,
};

/* ─────────────────────────── 驱动入口 ─────────────────────────── */

static int pwm_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;
    if (g_ll == NULL) {
        HDF_LOG_E("pwm bind: 未绑定 LL 实现（hdf_pwm_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    const hdf_pwm_cfg_t *cfg = (const hdf_pwm_cfg_t *)dev->desc->config;
    uint16_t duty = (cfg != NULL) ? cfg->duty_permille : 0u;
    if (duty > PWM_DUTY_MAX) {
        HDF_LOG_E("pwm bind: duty=%u 非法（0..1000）", duty);
        return HDF_E_INVAL;
    }

    pwm_dev_t *p = NULL;
    for (uint32_t i = 0; i < PWM_MAX_DEV; i++) {
        if (g_pwm[i].bus == NULL) { p = &g_pwm[i]; break; }
    }
    if (p == NULL) return HDF_E_NOMEM;

    hdf_bus_t *bus = hdf_bus_alloc(dev->desc->path, HDF_IFACE_PWM, 0);
    if (bus == NULL) return HDF_E_NOMEM;
    if (hdf_bus_bind_ll(bus, g_ll, g_hw) != HDF_OK) {
        hdf_bus_free(bus);
        return HDF_E_STATE;
    }

    memset(p, 0, sizeof(*p));
    p->bus     = bus;
    p->channel = (cfg != NULL) ? cfg->channel : 0u;
    p->freq_hz = (cfg != NULL) ? cfg->freq_hz : 0u;
    p->duty    = duty;

    dev->priv         = p;
    dev->service_type = HDF_IFACE_PWM;
    dev->service_abi  = HDF_ABI_PWM;
    return HDF_OK;
}

static int pwm_init(hdf_device_t dev)
{
    pwm_dev_t *p = (dev != NULL) ? (pwm_dev_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_STATE;

    uint32_t freq = (p->freq_hz != 0u) ? p->freq_hz : 1000u;   /* 未配置给 1 kHz */
    int rc = pwm_map(g_ll->init(g_hw, p->channel, freq, p->duty));
    if (rc != HDF_OK) return rc;

    p->freq_hz = freq;
    p->bus->speed = freq;
    hdf_bus_set_caps(p->bus, g_ll->caps);
    dev->caps        = g_ll->caps;
    dev->service_ops = &g_pwm_ops;
    return HDF_OK;
}

static void pwm_release(hdf_device_t dev)
{
    if (dev == NULL || dev->priv == NULL) return;
    pwm_dev_t *p = (pwm_dev_t *)dev->priv;
    hdf_bus_free(p->bus);
    p->bus    = NULL;
    dev->priv = NULL;
}

const hdf_driver_entry_t hdf_driver_pwm = {
    .name    = "pwm",
    .bind    = pwm_bind,
    .init    = pwm_init,
    .release = pwm_release,
};
