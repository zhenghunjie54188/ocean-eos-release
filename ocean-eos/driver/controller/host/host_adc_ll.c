/*
 * host_adc_ll.c —— ADC 控制器的 host（PC）后端
 *
 * 模拟范围：每个通道一个原始码值寄存器，按分辨率截断后返回。
 *   - 可以做"输入的物理量 → 码值 → mV"的完整换算链路验证
 *     （adc_core 的 read_mv 走的是同一条公式，不是测试里另抄一遍）
 *   - 支持读取计数断言，用于验证连续采样节流
 * 不模拟：采样保持时间、非线性、通道串扰、参考电压漂移。
 */

#include <string.h>

#include "hdf_internal.h"

#define HOST_ADC_CH 16u

static uint16_t g_raw[HOST_ADC_CH];
static uint8_t  g_bits;
static uint32_t g_reads;
static int      g_fail_left;

/* ─────────────────────────── LL ─────────────────────────── */

static int host_adc_init(void *hw, uint8_t channel, uint8_t resolution_bits)
{
    (void)hw;
    if (channel >= HOST_ADC_CH) return HDF_E_INVAL;
    if (resolution_bits < 8u || resolution_bits > 16u) return HDF_E_INVAL;

    g_bits = resolution_bits;
    return HDF_OK;
}

static int host_adc_read_raw(void *hw, uint8_t channel, uint16_t *raw)
{
    (void)hw;
    if (raw == NULL) return HDF_E_INVAL;
    if (g_fail_left > 0) { g_fail_left--; return HDF_E_IO; }
    if (channel >= HOST_ADC_CH) return HDF_E_INVAL;

    g_reads++;

    uint8_t bits = (g_bits == 0u) ? 12u : g_bits;
    uint32_t mask = (uint32_t)((1uL << bits) - 1uL);
    *raw = (uint16_t)(g_raw[channel] & mask);
    return HDF_OK;
}

static const adc_ll_ops_t g_host_adc_ll = {
    .init     = host_adc_init,
    .read_raw = host_adc_read_raw,
    .caps     = HDF_ADC_CAP_CONT | HDF_ADC_CAP_CALIB,
};

/* ─────────────────────────── 测试/诊断接口 ─────────────────────────── */

void hdf_host_adc_reset(void)
{
    memset(g_raw, 0, sizeof(g_raw));
    g_bits = 0;
    g_reads = 0;
    g_fail_left = 0;
}

void hdf_host_adc_set_raw(uint8_t ch, uint16_t raw)
{
    if (ch < HOST_ADC_CH) g_raw[ch] = raw;
}

uint32_t hdf_host_adc_reads(void) { return g_reads; }

void hdf_host_adc_fail_next(int n) { g_fail_left = n; }

int hdf_bring_host_adc(void)
{
    return hdf_adc_set_ll(&g_host_adc_ll, NULL);
}
