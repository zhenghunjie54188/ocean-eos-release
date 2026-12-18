/**
 * @file adc_if.h
 * @brief ADC 服务契约（HDI）
 * @ingroup group_hdf_adc
 */

/*
 * adc_if.h —— ADC 服务契约（HDI）
 *
 * read_mv 是"已换算值"，驱动负责按 vref 与实际分辨率折算；
 * read_raw 是原始码值，用于校准与产线测试。两个都要有：
 * 只给 mv 会丢掉量化信息，只给 raw 会让上层各自写换算（正是要消除的分裂）。
 */

#ifndef HDF_ADC_IF_H
#define HDF_ADC_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 总线级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*read_raw)(hdf_device_t dev, uint8_t channel, uint16_t *raw);
    int (*read_mv)(hdf_device_t dev, uint8_t channel, uint32_t *mv);
    int (*config)(hdf_device_t dev, uint8_t channel, uint8_t resolution_bits);
} adc_ops_t;

/* 控制器级能力位 */
#define HDF_ADC_CAP_CONT       (1u << 0)   /* 连续转换 */
#define HDF_ADC_CAP_DIFF       (1u << 1)   /* 差分输入 */
#define HDF_ADC_CAP_CALIB      (1u << 2)

typedef struct {
    uint8_t  channel;        /* 默认通道 */
    uint8_t  resolution;     /* 有效位数，如 12 */
    uint16_t vref_mv;        /* 参考电压（mV），0 = 驱动默认（3300） */
} hdf_adc_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_ADC_IF_H */
