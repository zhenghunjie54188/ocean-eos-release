/*
 * spi_core.c —— SPI 控制器核心（V0.2 新增；OS 无关、MCU 无关）
 *
 * 契约（12 号文档 §12.5）：
 *   S1 transfer 是全双工：tx 与 rx 长度必须相等，但不允许二者同时为 NULL。
 *      只写不读的器件请传一个全 0xFF 的 rx（SPI 物理上必然同时收发，
 *      "只写"只是上层不关心回来的字节）。
 *   S2 cs 不参与总线锁：CS 拉低与 transfer 之间被别的任务插进来，
 *      事务就废了。所以 CS + transfer 必须由**同一调用者**连续完成，
 *      这一条写进契约，由使用方保证（core 只保证 transfer 自身串行）。
 *   S3 模式（CPOL/CPHA）由 LL 声明支持范围，core 只校验 0..3。
 */

#include <string.h>

#include "hdf_internal.h"

#define SPI_MAX_BUS 2u
#define SPI_MAX_XFER_LEN 4096u

typedef struct {
    hdf_bus_t *bus;
    uint32_t   speed_hz;
    uint8_t    mode;
    uint8_t    cs_mode;      /* 1 = 软件 CS */
    uint8_t    cs_pin;
} spi_bus_t;

static spi_bus_t g_spi[SPI_MAX_BUS];

static const spi_ll_ops_t *g_ll;
static void               *g_hw;

int hdf_spi_set_ll(const spi_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->init == NULL || ll->transfer == NULL) return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    return HDF_OK;
}

const spi_ll_ops_t *hdf_spi_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

static int spi_map(int rc)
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

static int spi_op_transfer(hdf_device_t dev, const uint8_t *tx, uint8_t *rx,
                           size_t len, uint32_t timeout_us)
{
    spi_bus_t *s = (dev != NULL) ? (spi_bus_t *)dev->priv : NULL;
    if (s == NULL) return HDF_E_INVAL;
    if (len == 0) return HDF_OK;
    if (len > SPI_MAX_XFER_LEN) return HDF_E_INVAL;
    if (tx == NULL && rx == NULL) return HDF_E_INVAL;

    int rc = hdf_bus_lock(s->bus, timeout_us);
    if (rc != HDF_OK) return rc;

    rc = spi_map(g_ll->transfer(g_hw, tx, rx, len, timeout_us));
    hdf_bus_on_xfer(s->bus, rc);

    (void)hdf_bus_unlock(s->bus);
    return rc;
}

static int spi_op_cs(hdf_device_t dev, uint8_t level)
{
    spi_bus_t *s = (dev != NULL) ? (spi_bus_t *)dev->priv : NULL;
    if (s == NULL) return HDF_E_INVAL;
    if (g_ll->cs == NULL) return HDF_E_UNSUP;      /* 硬件 CS：由控制器自动管 */
    if (!s->cs_mode) return HDF_E_UNSUP;

    return spi_map(g_ll->cs(g_hw, (level != 0u) ? 1u : 0u));
}

static const spi_ops_t g_spi_ops = {
    .transfer = spi_op_transfer,
    .cs       = spi_op_cs,
};

/* ─────────────────────────── 驱动入口 ─────────────────────────── */

static int spi_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;
    if (g_ll == NULL) {
        HDF_LOG_E("spi bind: 未绑定 LL 实现（hdf_spi_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    const hdf_spi_cfg_t *cfg = (const hdf_spi_cfg_t *)dev->desc->config;
    uint32_t speed = (cfg != NULL && cfg->speed_hz != 0u) ? cfg->speed_hz : 1000000u;
    uint8_t  mode  = (cfg != NULL) ? cfg->mode : 0u;
    if (mode > 3u) {
        HDF_LOG_E("spi bind: mode=%u 非法（0..3）", mode);
        return HDF_E_INVAL;
    }

    spi_bus_t *s = NULL;
    for (uint32_t i = 0; i < SPI_MAX_BUS; i++) {
        if (g_spi[i].bus == NULL) { s = &g_spi[i]; break; }
    }
    if (s == NULL) return HDF_E_NOMEM;

    hdf_bus_t *bus = hdf_bus_alloc(dev->desc->path, HDF_IFACE_SPI, speed);
    if (bus == NULL) return HDF_E_NOMEM;
    if (hdf_bus_bind_ll(bus, g_ll, g_hw) != HDF_OK) {
        hdf_bus_free(bus);
        return HDF_E_STATE;
    }

    memset(s, 0, sizeof(*s));
    s->bus      = bus;
    s->speed_hz = speed;
    s->mode     = mode;
    s->cs_mode  = (cfg != NULL && cfg->cs_pin != 0xFFu) ? 1u : 0u;
    s->cs_pin   = (cfg != NULL) ? cfg->cs_pin : 0xFFu;

    dev->priv         = s;
    dev->service_type = HDF_IFACE_SPI;
    dev->service_abi  = HDF_ABI_SPI;
    return HDF_OK;
}

static int spi_init(hdf_device_t dev)
{
    spi_bus_t *s = (dev != NULL) ? (spi_bus_t *)dev->priv : NULL;
    if (s == NULL) return HDF_E_STATE;

    int rc = spi_map(g_ll->init(g_hw, s->speed_hz, s->mode));
    if (rc != HDF_OK) return rc;

    /* 软件 CS 只在 LL 提供 cs 且能力位声明时才可用（B3） */
    uint32_t caps = g_ll->caps;
    if (s->cs_mode && g_ll->cs != NULL && !(caps & HDF_SPI_CAP_CS_SW))
        caps |= HDF_SPI_CAP_CS_SW;

    hdf_bus_set_caps(s->bus, caps);
    dev->caps        = caps;
    dev->service_ops = &g_spi_ops;
    return HDF_OK;
}

static void spi_release(hdf_device_t dev)
{
    if (dev == NULL || dev->priv == NULL) return;
    spi_bus_t *s = (spi_bus_t *)dev->priv;
    hdf_bus_free(s->bus);
    s->bus    = NULL;
    dev->priv = NULL;
}

const hdf_driver_entry_t hdf_driver_spi_bus = {
    .name    = "spi_bus",
    .bind    = spi_bind,
    .init    = spi_init,
    .release = spi_release,
};
