/**
 * @file sensor_if.h
 * @brief 传感器服务契约（HDI，器件类）
 * @ingroup group_hdf_sensor
 */

/*
 * sensor_if.h —— 传感器服务契约（HDI，器件类）
 *
 * 与总线类的区别：这里描述的是"器件语义"（温度/湿度），不是"控制器语义"。
 * 正因如此它才能跨芯片：任何接了 SHT30 的板子都实现这三条。
 */

#ifndef HDF_SENSOR_IF_H
#define HDF_SENSOR_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 器件级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*read)(hdf_device_t dev, float *temp_c, float *rh);
    int (*read_raw)(hdf_device_t dev, int32_t *out, uint8_t *count);
    int (*self_test)(hdf_device_t dev);
} sensor_ops_t;

/* SHT30 驱动私有配置（属器件，不属契约基类，但放同一头以免器件头满天飞） */
typedef struct {
    const char *bus_role;    /* 依赖的 I2C 设备角色，如 "i2c.main" */
    uint32_t    sample_ms;   /* 建议采样周期，仅供上层调度参考 */
} sht30_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_SENSOR_IF_H */
