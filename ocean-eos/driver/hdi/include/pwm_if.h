/**
 * @file pwm_if.h
 * @brief PWM 服务契约（HDI）
 * @ingroup group_hdf_pwm
 */

/*
 * pwm_if.h —— PWM 服务契约（HDI）
 *
 * 语义约定（写进契约，避免各驱动各解释）：
 *   - freq_hz = 0 表示"保持当前频率不动"，不是关闭；关闭用 enable(0)
 *   - duty_permille 是千分比（0..1000），不用 0..100 的百分比：
 *     8 位定时器在 20 kHz 下占空比分辨率往往只有 1/100 级，
 *     千分比能表达"1/256"这类硬件真实粒度而不丢信息
 *   - 越界值返回 HDF_E_INVAL，不做静默钳位（钳位会让上层以为设成功了）
 */

#ifndef HDF_PWM_IF_H
#define HDF_PWM_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 总线级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*set)(hdf_device_t dev, uint32_t freq_hz, uint16_t duty_permille);
    int (*enable)(hdf_device_t dev, uint8_t en);
    int (*polarity)(hdf_device_t dev, uint8_t invert);   /* 0=高有效 1=低有效 */
} pwm_ops_t;

/* 通道级能力位 */
#define HDF_PWM_CAP_INVERT     (1u << 0)   /* 可反相 */
#define HDF_PWM_CAP_CENTER     (1u << 1)   /* 中央对齐 */
#define HDF_PWM_CAP_BURST      (1u << 2)

typedef struct {
    uint8_t  channel;        /* 定时器通道 */
    uint32_t freq_hz;        /* 初始频率，0 = 由驱动给默认值 */
    uint16_t duty_permille;  /* 初始占空比 0..1000 */
} hdf_pwm_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_PWM_IF_H */
