/*
 * i2c_core.c —— I2C 总线核心（OS 无关、MCU 无关）
 *
 * 职责边界（02 §2.5）：
 *   本文件        —— 事务模型、总线互斥、重试、错误映射
 *   mcu 下的 LL   —— 只操作寄存器，实现 i2c_ll_ops_t
 *
 * 存在的价值：把"总线怎么用"的知识集中一次，而不是每个器件驱动各写一遍
 * （重试几次、失败等多久、超时怎么换算）。
 *
 * V0.2（D-V2-7）：总线对象改用 hdf_bus，互斥/统计/LL 绑定不再由本文件自建。
 * 对外 API 与行为（重试 3 次、错误映射）保持不变，仅内部收口。
 */

#include <stddef.h>

#include "hdf_internal.h"

/* 总线互斥需要的唯一 OS 能力：走驱动侧薄壳，不直接 include KAL 头（D-V5-3） */
#include "drv_osal.h"

#define I2C_RETRY       3u
#define I2C_RECOVER_US  1000u      /* 失败后的总线恢复间隔 */

static const i2c_ll_ops_t *g_ll;
static void               *g_hw;

int hdf_i2c_set_ll(const i2c_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->init == NULL || ll->transfer == NULL) return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    (void)hdf_ll_bind(HDF_IFACE_I2C, (const void *)ll, hw);
    return HDF_OK;
}

const i2c_ll_ops_t *hdf_i2c_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

/* ─────────────────────────── 事务 ─────────────────────────── */

static int i2c_do_transfer(hdf_bus_t *bus, uint16_t addr,
                           const uint8_t *tx, size_t txlen,
                           uint8_t *rx, size_t rxlen, uint32_t timeout_us)
{
    if (g_ll == NULL) return HDF_E_NODEV;

    int ret = HDF_E_IO;

    /* 先加锁再重试：不能让两个任务在总线上交错重试 */
    if (hdf_bus_lock(bus, timeout_us) != HDF_OK) return HDF_E_BUSY;

    for (uint32_t attempt = 0; attempt < I2C_RETRY; attempt++) {
        ret = g_ll->transfer(g_hw, addr, tx, txlen, rx, rxlen, timeout_us);
        if (ret == HDF_OK) break;

        /* 总线恢复间隔：忙等由 LL 负责，这里允许调度 */
        if (attempt + 1u < I2C_RETRY)
            (void)drv_sleep_us(I2C_RECOVER_US);
    }

    hdf_bus_on_xfer(bus, ret);
    (void)hdf_bus_unlock(bus);

    if (ret == HDF_OK) return HDF_OK;
    return (ret == HDF_E_TIMEOUT) ? HDF_E_TIMEOUT : HDF_E_IO;
}

static int i2c_op_transfer(hdf_device_t dev, uint16_t addr7,
                           const uint8_t *tx, size_t txlen,
                           uint8_t *rx, size_t rxlen, uint32_t timeout_us)
{
    if (dev == NULL || dev->priv == NULL) return HDF_E_INVAL;
    if (tx == NULL && txlen > 0) return HDF_E_INVAL;
    if (rx == NULL && rxlen > 0) return HDF_E_INVAL;
    if (addr7 > 0x7Fu) return HDF_E_INVAL;

    return i2c_do_transfer((hdf_bus_t *)dev->priv, addr7, tx, txlen, rx, rxlen, timeout_us);
}

/*
 * probe：只发地址，不发数据。成功说明器件 ACK 了。
 * 用途：上电自检"这个地址上到底有没有器件"，比读一个寄存器更不容易误判。
 */
static int i2c_op_probe(hdf_device_t dev, uint16_t addr7, uint32_t timeout_us)
{
    if (dev == NULL || dev->priv == NULL) return HDF_E_INVAL;
    if (addr7 > 0x7Fu) return HDF_E_INVAL;

    return i2c_do_transfer((hdf_bus_t *)dev->priv, addr7, NULL, 0, NULL, 0, timeout_us);
}

static const i2c_ops_t g_i2c_ops = {
    .transfer = i2c_op_transfer,
    .probe    = i2c_op_probe,
};

/* ─────────────────────────── 驱动入口 ─────────────────────────── */

static int i2c_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;

    const hdf_i2c_cfg_t *cfg = (const hdf_i2c_cfg_t *)dev->desc->config;
    if (cfg == NULL || cfg->speed_hz == 0) {
        HDF_LOG_E("i2c bind: %s 缺少 cfg.speed_hz",
                  (dev->desc->path != NULL) ? dev->desc->path : "?");
        return HDF_E_INVAL;
    }
    if (g_ll == NULL) {
        HDF_LOG_E("i2c bind: 未绑定 LL 实现（hdf_i2c_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    hdf_bus_t *bus = hdf_bus_alloc(dev->desc->path, HDF_IFACE_I2C, cfg->speed_hz);
    if (bus == NULL) return HDF_E_NOMEM;
    if (hdf_bus_bind_ll(bus, g_ll, g_hw) != HDF_OK) {
        hdf_bus_free(bus);
        return HDF_E_STATE;
    }

    dev->priv         = bus;
    dev->service_type = HDF_IFACE_I2C;
    dev->service_abi  = HDF_ABI_I2C;
    dev->caps         = g_ll->caps;
    return HDF_OK;
}

static int i2c_init(hdf_device_t dev)
{
    hdf_bus_t *bus = (dev != NULL) ? (hdf_bus_t *)dev->priv : NULL;
    if (bus == NULL) return HDF_E_STATE;

    int rc = g_ll->init(g_hw, bus->speed);
    if (rc != HDF_OK) return rc;

    hdf_bus_set_caps(bus, g_ll->caps);
    dev->service_ops = &g_i2c_ops;      /* 控制器就绪后才对外暴露接口 */
    return HDF_OK;
}

static void i2c_release(hdf_device_t dev)
{
    if (dev != NULL && dev->priv != NULL) {
        hdf_bus_free((hdf_bus_t *)dev->priv);
        dev->priv = NULL;
    }
}

const hdf_driver_entry_t hdf_driver_i2c_bus = {
    .name    = "i2c_bus",
    .bind    = i2c_bind,
    .init    = i2c_init,
    .release = i2c_release,
};
