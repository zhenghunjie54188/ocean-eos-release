/*
 * host_spi_ll.c —— SPI 控制器的 host（PC）后端
 *
 * 模拟范围：
 *   - 全双工：rx 由统一 mock 层（hdf_mock_dispatch）的器件模型填充
 *   - 无模型时按真实总线语义填 0xFF（MISO 上拉/悬空时读到的就是它）
 *   - CS 电平与翻转次数可断言（用于验证"CS 与 transfer 的先后顺序"）
 * 不模拟：时钟极性/相位造成的采样差异、片选建立保持时间。
 *   这两项只能上板用逻辑分析仪看，mock 强行模拟只会给人假信心。
 */

#include <string.h>

#include "hdf_internal.h"

static uint32_t g_speed_hz;
static uint8_t  g_mode;
static uint32_t g_xfers;
static uint32_t g_cs_changes;
static int      g_last_cs = 1;      /* 空闲高电平 */
static int      g_fail_left;

/* ─────────────────────────── LL ─────────────────────────── */

static int host_spi_init(void *hw, uint32_t speed_hz, uint8_t mode)
{
    (void)hw;
    if (speed_hz == 0u || mode > 3u) return HDF_E_INVAL;

    g_speed_hz = speed_hz;
    g_mode     = mode;
    return HDF_OK;
}

static int host_spi_transfer(void *hw, const uint8_t *tx, uint8_t *rx,
                             size_t len, uint32_t timeout_us)
{
    (void)hw; (void)timeout_us;
    if (len == 0) return HDF_OK;
    if (tx == NULL && rx == NULL) return HDF_E_INVAL;

    if (g_fail_left > 0) { g_fail_left--; return HDF_E_IO; }

    g_xfers++;

    if (rx == NULL) return HDF_OK;      /* 只写：不关心 MISO */

    int rc = hdf_mock_dispatch(HDF_MOCK_SPI, 0u, tx, len, rx, len);
    if (rc == HDF_E_NODEV) {            /* 总线上没挂模型 = MISO 悬空 */
        memset(rx, 0xFF, len);
        return HDF_OK;
    }
    return rc;
}

static int host_spi_cs(void *hw, uint8_t level)
{
    (void)hw;
    g_last_cs = (level != 0u) ? 1 : 0;
    g_cs_changes++;
    return HDF_OK;
}

static const spi_ll_ops_t g_host_spi_ll = {
    .init     = host_spi_init,
    .transfer = host_spi_transfer,
    .cs       = host_spi_cs,
    .caps     = HDF_SPI_CAP_CS_SW | HDF_SPI_CAP_CS_HW,
};

/* ─────────────────────────── 测试/诊断接口 ─────────────────────────── */

void hdf_host_spi_reset(void)
{
    g_speed_hz   = 0;
    g_mode       = 0;
    g_xfers      = 0;
    g_cs_changes = 0;
    g_last_cs    = 1;
    g_fail_left  = 0;
}

uint32_t hdf_host_spi_xfers(void)      { return g_xfers; }
uint32_t hdf_host_spi_cs_changes(void) { return g_cs_changes; }
int      hdf_host_spi_last_cs(void)    { return g_last_cs; }
uint32_t hdf_host_spi_speed(void)      { return g_speed_hz; }
uint32_t hdf_host_spi_mode(void)       { return g_mode; }

void hdf_host_spi_fail_next(int n) { g_fail_left = n; }

int hdf_bring_host_spi(void)
{
    return hdf_spi_set_ll(&g_host_spi_ll, NULL);
}
