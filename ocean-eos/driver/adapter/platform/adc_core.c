/*
 * adc_core.c —— ADC 控制器核心（V0.2 新增，D-V2-4；OS 无关、MCU 无关）
 *
 * 契约（12 号文档 §12.7）：
 *   A1 两个读数入口都要有：read_raw 给校准/产线，read_mv 给业务。
 *      只提供 mv 会丢掉量化信息；只提供 raw 会让每个上层各写一遍换算（要消除的分裂）。
 *   A2 read_mv 的换算由本层做（vref 与分辨率来自配置），公式：
 *        mv = raw * vref_mv / ((1 << bits) - 1)
 *      用 64 位中间量，避免 12bit×3300 在 16 位上溢出。
 *   A3 resolution 变更必须走 config，并同步更新换算所用的位数；
 *      直接改寄存器不改这里，会出现"读数偏差恒定倍数"这类很难查的问题。
 *   A4 无硬件（R4）：仅 mock/host 后端验证，上板复核列 V0.3。
 */

#include <string.h>

#include "hdf_internal.h"

#define ADC_MAX_DEV     4u
#define ADC_BITS_MIN    8u
#define ADC_BITS_MAX    16u
#define ADC_VREF_DEF_MV 3300u
#define ADC_CH_MAX      16u

typedef struct {
    hdf_bus_t *bus;
    uint8_t    channel;
    uint8_t    resolution;
    uint16_t   vref_mv;
} adc_dev_t;

static adc_dev_t g_adc[ADC_MAX_DEV];

static const adc_ll_ops_t *g_ll;
static void               *g_hw;

int hdf_adc_set_ll(const adc_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->init == NULL || ll->read_raw == NULL) return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    return HDF_OK;
}

const adc_ll_ops_t *hdf_adc_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

static int adc_map(int rc)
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

/* 通道号：0 表示"用设备默认通道"（便于上层不关心板级接线） */
static int adc_pick_channel(const adc_dev_t *a, uint8_t ch, uint8_t *out)
{
    uint8_t c = (ch == 0xFFu) ? a->channel : ch;
    if (c >= ADC_CH_MAX) return HDF_E_INVAL;
    *out = c;
    return HDF_OK;
}

/* ─────────────────────────── ops ─────────────────────────── */

static int adc_op_read_raw(hdf_device_t dev, uint8_t channel, uint16_t *raw)
{
    adc_dev_t *a = (dev != NULL) ? (adc_dev_t *)dev->priv : NULL;
    if (a == NULL || raw == NULL) return HDF_E_INVAL;

    uint8_t ch = 0;
    int rc = adc_pick_channel(a, channel, &ch);
    if (rc != HDF_OK) return rc;

    rc = hdf_bus_lock(a->bus, 10000u);
    if (rc != HDF_OK) return rc;

    rc = adc_map(g_ll->read_raw(g_hw, ch, raw));
    hdf_bus_on_xfer(a->bus, rc);

    (void)hdf_bus_unlock(a->bus);
    return rc;
}

static int adc_op_read_mv(hdf_device_t dev, uint8_t channel, uint32_t *mv)
{
    adc_dev_t *a = (dev != NULL) ? (adc_dev_t *)dev->priv : NULL;
    if (a == NULL || mv == NULL) return HDF_E_INVAL;

    uint16_t raw = 0;
    int rc = adc_op_read_raw(dev, channel, &raw);
    if (rc != HDF_OK) return rc;

    /* A2：64 位中间量，避免 16 位溢出 */
    uint32_t full = (uint32_t)((1uL << a->resolution) - 1uL);
    *mv = (uint32_t)(((uint64_t)raw * (uint64_t)a->vref_mv) / (uint64_t)full);
    return HDF_OK;
}

static int adc_op_config(hdf_device_t dev, uint8_t channel, uint8_t resolution_bits)
{
    adc_dev_t *a = (dev != NULL) ? (adc_dev_t *)dev->priv : NULL;
    if (a == NULL) return HDF_E_INVAL;
    if (resolution_bits < ADC_BITS_MIN || resolution_bits > ADC_BITS_MAX)
        return HDF_E_INVAL;

    uint8_t ch = 0;
    int rc = adc_pick_channel(a, channel, &ch);
    if (rc != HDF_OK) return rc;

    rc = hdf_bus_lock(a->bus, 10000u);
    if (rc != HDF_OK) return rc;

    rc = adc_map(g_ll->init(g_hw, ch, resolution_bits));
    if (rc == HDF_OK) a->resolution = resolution_bits;      /* A3 */

    (void)hdf_bus_unlock(a->bus);
    return rc;
}

static const adc_ops_t g_adc_ops = {
    .read_raw = adc_op_read_raw,
    .read_mv  = adc_op_read_mv,
    .config   = adc_op_config,
};

/* ─────────────────────────── 驱动入口 ─────────────────────────── */

static int adc_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;
    if (g_ll == NULL) {
        HDF_LOG_E("adc bind: 未绑定 LL 实现（hdf_adc_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    const hdf_adc_cfg_t *cfg = (const hdf_adc_cfg_t *)dev->desc->config;
    uint8_t  res  = (cfg != NULL && cfg->resolution != 0u) ? cfg->resolution : 12u;
    uint16_t vref = (cfg != NULL && cfg->vref_mv != 0u) ? cfg->vref_mv : ADC_VREF_DEF_MV;
    uint8_t  ch   = (cfg != NULL) ? cfg->channel : 0u;

    if (res < ADC_BITS_MIN || res > ADC_BITS_MAX || ch >= ADC_CH_MAX) {
        HDF_LOG_E("adc bind: 配置非法（res=%u ch=%u）", res, ch);
        return HDF_E_INVAL;
    }

    adc_dev_t *a = NULL;
    for (uint32_t i = 0; i < ADC_MAX_DEV; i++) {
        if (g_adc[i].bus == NULL) { a = &g_adc[i]; break; }
    }
    if (a == NULL) return HDF_E_NOMEM;

    hdf_bus_t *bus = hdf_bus_alloc(dev->desc->path, HDF_IFACE_ADC, 0);
    if (bus == NULL) return HDF_E_NOMEM;
    if (hdf_bus_bind_ll(bus, g_ll, g_hw) != HDF_OK) {
        hdf_bus_free(bus);
        return HDF_E_STATE;
    }

    memset(a, 0, sizeof(*a));
    a->bus        = bus;
    a->channel    = ch;
    a->resolution = res;
    a->vref_mv    = vref;

    dev->priv         = a;
    dev->service_type = HDF_IFACE_ADC;
    dev->service_abi  = HDF_ABI_ADC;
    return HDF_OK;
}

static int adc_init(hdf_device_t dev)
{
    adc_dev_t *a = (dev != NULL) ? (adc_dev_t *)dev->priv : NULL;
    if (a == NULL) return HDF_E_STATE;

    int rc = adc_map(g_ll->init(g_hw, a->channel, a->resolution));
    if (rc != HDF_OK) return rc;

    hdf_bus_set_caps(a->bus, g_ll->caps);
    dev->caps        = g_ll->caps;
    dev->service_ops = &g_adc_ops;
    return HDF_OK;
}

static void adc_release(hdf_device_t dev)
{
    if (dev == NULL || dev->priv == NULL) return;
    adc_dev_t *a = (adc_dev_t *)dev->priv;
    hdf_bus_free(a->bus);
    a->bus    = NULL;
    dev->priv = NULL;
}

const hdf_driver_entry_t hdf_driver_adc = {
    .name    = "adc",
    .bind    = adc_bind,
    .init    = adc_init,
    .release = adc_release,
};
