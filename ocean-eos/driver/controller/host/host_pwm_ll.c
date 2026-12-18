/*
 * host_pwm_ll.c —— PWM 控制器的 host（PC）后端
 *
 * 模拟范围：频率/占空比/使能/极性四组寄存器镜像，可逐通道读回。
 * 用途：
 *   1. 无硬件也能断言"设定值真的下发到了控制器"（R4：仅 mock 验证）
 *   2. 给上层组件（电机/背光）做逻辑联调时的替身
 * 不模拟：实际波形、死区时间、互补输出。上板复核列 V0.3。
 */

#include <string.h>

#include "hdf_internal.h"

#define HOST_PWM_CH 4u
#define HOST_PWM_DUTY_MAX 1000u

typedef struct {
    uint32_t freq_hz;
    uint16_t duty;
    uint8_t  enabled;
    uint8_t  inverted;
} host_pwm_reg_t;

static host_pwm_reg_t g_reg[HOST_PWM_CH];
static int            g_fail_left;

/* ─────────────────────────── LL ─────────────────────────── */

static int host_pwm_init(void *hw, uint8_t channel, uint32_t freq_hz, uint16_t duty_permille)
{
    (void)hw;
    if (channel >= HOST_PWM_CH) return HDF_E_INVAL;
    if (freq_hz == 0u || duty_permille > HOST_PWM_DUTY_MAX) return HDF_E_INVAL;

    g_reg[channel].freq_hz = freq_hz;
    g_reg[channel].duty    = duty_permille;
    g_reg[channel].enabled = 0;          /* 与真实定时器一致：配置后不自动输出 */
    return HDF_OK;
}

static int host_pwm_set(void *hw, uint8_t channel, uint32_t freq_hz, uint16_t duty_permille)
{
    (void)hw;
    if (g_fail_left > 0) { g_fail_left--; return HDF_E_IO; }
    if (channel >= HOST_PWM_CH) return HDF_E_INVAL;
    if (freq_hz == 0u || duty_permille > HOST_PWM_DUTY_MAX) return HDF_E_INVAL;

    g_reg[channel].freq_hz = freq_hz;
    g_reg[channel].duty    = duty_permille;
    return HDF_OK;
}

static int host_pwm_enable(void *hw, uint8_t channel, uint8_t en)
{
    (void)hw;
    if (g_fail_left > 0) { g_fail_left--; return HDF_E_IO; }
    if (channel >= HOST_PWM_CH) return HDF_E_INVAL;

    g_reg[channel].enabled = (en != 0u) ? 1u : 0u;
    return HDF_OK;
}

static int host_pwm_polarity(void *hw, uint8_t channel, uint8_t invert)
{
    (void)hw;
    if (channel >= HOST_PWM_CH) return HDF_E_INVAL;

    g_reg[channel].inverted = (invert != 0u) ? 1u : 0u;
    return HDF_OK;
}

static const pwm_ll_ops_t g_host_pwm_ll = {
    .init     = host_pwm_init,
    .set      = host_pwm_set,
    .enable   = host_pwm_enable,
    .polarity = host_pwm_polarity,
    .caps     = HDF_PWM_CAP_INVERT,
};

/* ─────────────────────────── 测试/诊断接口 ─────────────────────────── */

void hdf_host_pwm_reset(void)
{
    memset(g_reg, 0, sizeof(g_reg));
    g_fail_left = 0;
}

uint32_t hdf_host_pwm_freq(uint8_t ch)    { return (ch < HOST_PWM_CH) ? g_reg[ch].freq_hz : 0u; }
uint16_t hdf_host_pwm_duty(uint8_t ch)    { return (ch < HOST_PWM_CH) ? g_reg[ch].duty : 0u; }
uint8_t  hdf_host_pwm_enabled(uint8_t ch) { return (ch < HOST_PWM_CH) ? g_reg[ch].enabled : 0u; }
uint8_t  hdf_host_pwm_inverted(uint8_t ch){ return (ch < HOST_PWM_CH) ? g_reg[ch].inverted : 0u; }

void hdf_host_pwm_fail_next(int n) { g_fail_left = n; }

int hdf_bring_host_pwm(void)
{
    return hdf_pwm_set_ll(&g_host_pwm_ll, NULL);
}
