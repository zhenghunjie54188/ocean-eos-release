/*
 * uart_core.c —— UART 控制器核心（V0.2 新增；OS 无关、MCU 无关）
 *
 * 契约（12 号文档 §12.4，驱动与组件都必须遵守）：
 *   U1 write 是"整块发出"语义：要么全发出，要么返回错误。
 *      不允许出现"发了一半还返回 HDF_OK"——上层无法判断该重发多少。
 *   U2 read 返回**实际**字节数（*got）；超时返回 HDF_E_TIMEOUT 且 *got 仍然有效
 *      （可能已经收到部分数据）。把"超时"和"一个字节都没收到"混为一谈，
 *      会让上层在协议解析里丢帧。
 *   U3 config 先校验后下发：校验失败不得改动硬件，避免"改了一半"的状态。
 *   U4 能力位由 LL 声明（ll->caps），core 只转达并据此拦非法配置。
 *      未声明(0) 表示"只保证基本语义"，此时只做范围校验，不拦扩展模式。
 */

#include <string.h>

#include "hdf_internal.h"

#define UART_MAX_DEV 2u

typedef struct {
    hdf_bus_t *bus;
    uint32_t   baud;
    uint8_t    databits;
    uint8_t    parity;      /* 0=无 1=奇 2=偶 */
    uint8_t    stopbits;
} uart_dev_t;

static uart_dev_t g_uart[UART_MAX_DEV];

static const uart_ll_ops_t *g_ll;
static void                *g_hw;

int hdf_uart_set_ll(const uart_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->init == NULL || ll->write == NULL || ll->read == NULL)
        return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    return HDF_OK;
}

const uart_ll_ops_t *hdf_uart_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

/* LL 错误 → 统一错误码：只透传有明确语义的，其余一律归 IO */
static int uart_map(int rc)
{
    switch (rc) {
    case HDF_OK:          return HDF_OK;
    case HDF_E_TIMEOUT:
    case HDF_E_IO:
    case HDF_E_INVAL:
    case HDF_E_UNSUP:
    case HDF_E_NOMEM:
    case HDF_E_BUSY:      return rc;
    default:              return HDF_E_IO;
    }
}

/* 帧格式是否被 LL 声明支持（U4） */
static int uart_frame_supported(uint32_t caps, uint8_t databits,
                               uint8_t parity, uint8_t stopbits)
{
    if (caps == 0u) return 1;                     /* 未声明 → 只做范围校验 */

    if (databits == 5u && !(caps & HDF_UART_CAP_5BIT)) return 0;
    if (databits == 6u && !(caps & HDF_UART_CAP_6BIT)) return 0;
    if (databits == 7u && !(caps & HDF_UART_CAP_7BIT)) return 0;
    if (databits == 8u && !(caps & HDF_UART_CAP_8BIT)) return 0;
    if (parity != 0u && !(caps & HDF_UART_CAP_PARITY)) return 0;
    if (stopbits == 2u && !(caps & HDF_UART_CAP_2STOP)) return 0;
    return 1;
}

static int uart_frame_valid(uint8_t databits, uint8_t parity, uint8_t stopbits)
{
    if (databits < 5u || databits > 8u) return 0;
    if (parity > 2u) return 0;
    if (stopbits != 1u && stopbits != 2u) return 0;
    return 1;
}

/* ─────────────────────────── ops ─────────────────────────── */

static int uart_op_write(hdf_device_t dev, const void *buf, size_t len, uint32_t timeout_us)
{
    uart_dev_t *u = (dev != NULL) ? (uart_dev_t *)dev->priv : NULL;
    if (u == NULL || (buf == NULL && len > 0)) return HDF_E_INVAL;
    if (len == 0) return HDF_OK;

    int rc = hdf_bus_lock(u->bus, timeout_us);
    if (rc != HDF_OK) return rc;

    rc = uart_map(g_ll->write(g_hw, buf, len, timeout_us));
    hdf_bus_on_xfer(u->bus, rc);

    (void)hdf_bus_unlock(u->bus);
    return rc;
}

static int uart_op_read(hdf_device_t dev, void *buf, size_t len,
                        uint32_t timeout_us, size_t *got)
{
    uart_dev_t *u = (dev != NULL) ? (uart_dev_t *)dev->priv : NULL;
    if (u == NULL || buf == NULL || got == NULL || len == 0) return HDF_E_INVAL;

    *got = 0;

    int rc = hdf_bus_lock(u->bus, timeout_us);
    if (rc != HDF_OK) return rc;

    rc = uart_map(g_ll->read(g_hw, buf, len, timeout_us, got));
    hdf_bus_on_xfer(u->bus, rc);

    (void)hdf_bus_unlock(u->bus);
    return rc;
}

static int uart_op_config(hdf_device_t dev, uint32_t baud, uint8_t databits,
                          uint8_t parity, uint8_t stopbits)
{
    uart_dev_t *u = (dev != NULL) ? (uart_dev_t *)dev->priv : NULL;
    if (u == NULL) return HDF_E_INVAL;
    if (baud == 0u) return HDF_E_INVAL;
    if (!uart_frame_valid(databits, parity, stopbits)) return HDF_E_INVAL;
    if (!uart_frame_supported(hdf_bus_caps(u->bus), databits, parity, stopbits))
        return HDF_E_UNSUP;

    /* U3：锁内一次下发，LL 要么整帧生效，要么保持原样 */
    int rc = hdf_bus_lock(u->bus, 10000u);
    if (rc != HDF_OK) return rc;

    rc = uart_map(g_ll->init(g_hw, baud, databits, parity, stopbits));
    if (rc == HDF_OK) {
        u->baud     = baud;
        u->databits = databits;
        u->parity   = parity;
        u->stopbits = stopbits;
        u->bus->speed = baud;
    }

    (void)hdf_bus_unlock(u->bus);
    return rc;
}

static const uart_ops_t g_uart_ops = {
    .write  = uart_op_write,
    .read   = uart_op_read,
    .config = uart_op_config,
};

/* ─────────────────────────── 驱动入口 ─────────────────────────── */

static int uart_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;

    const hdf_uart_cfg_t *cfg = (const hdf_uart_cfg_t *)dev->desc->config;
    if (g_ll == NULL) {
        HDF_LOG_E("uart bind: 未绑定 LL 实现（hdf_uart_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    uint32_t baud  = (cfg != NULL && cfg->baud != 0u) ? cfg->baud : 115200u;
    uint8_t  dbits = (cfg != NULL && cfg->databits != 0u) ? cfg->databits : 8u;
    uint8_t  par   = (cfg != NULL) ? cfg->parity : 0u;
    uint8_t  stop  = (cfg != NULL && cfg->stopbits != 0u) ? cfg->stopbits : 1u;

    if (!uart_frame_valid(dbits, par, stop)) {
        HDF_LOG_E("uart bind: 帧格式非法 %u%u%u（%s）", dbits, par, stop,
                  (dev->desc->path != NULL) ? dev->desc->path : "?");
        return HDF_E_INVAL;
    }

    uart_dev_t *u = NULL;
    for (uint32_t i = 0; i < UART_MAX_DEV; i++) {
        if (g_uart[i].bus == NULL) { u = &g_uart[i]; break; }
    }
    if (u == NULL) return HDF_E_NOMEM;

    hdf_bus_t *bus = hdf_bus_alloc(dev->desc->path, HDF_IFACE_UART, baud);
    if (bus == NULL) return HDF_E_NOMEM;
    if (hdf_bus_bind_ll(bus, g_ll, g_hw) != HDF_OK) {
        hdf_bus_free(bus);
        return HDF_E_STATE;
    }

    memset(u, 0, sizeof(*u));
    u->bus      = bus;
    u->baud     = baud;
    u->databits = dbits;
    u->parity   = par;
    u->stopbits = stop;

    dev->priv         = u;
    dev->service_type = HDF_IFACE_UART;
    dev->service_abi  = HDF_ABI_UART;
    return HDF_OK;
}

static int uart_init(hdf_device_t dev)
{
    uart_dev_t *u = (dev != NULL) ? (uart_dev_t *)dev->priv : NULL;
    if (u == NULL) return HDF_E_STATE;

    int rc = uart_map(g_ll->init(g_hw, u->baud, u->databits, u->parity, u->stopbits));
    if (rc != HDF_OK) return rc;

    hdf_bus_set_caps(u->bus, g_ll->caps);
    dev->caps        = g_ll->caps;          /* B3：能力位对上层可见 */
    dev->service_ops = &g_uart_ops;         /* 就绪后才对外暴露 */
    return HDF_OK;
}

static void uart_release(hdf_device_t dev)
{
    if (dev == NULL || dev->priv == NULL) return;
    uart_dev_t *u = (uart_dev_t *)dev->priv;
    hdf_bus_free(u->bus);
    u->bus    = NULL;
    dev->priv = NULL;
}

const hdf_driver_entry_t hdf_driver_uart = {
    .name    = "uart",
    .bind    = uart_bind,
    .init    = uart_init,
    .release = uart_release,
};
