/**
 * @file i2c_if.h
 * @brief I2C 服务契约（HDI）
 * @ingroup group_hdf_i2c
 */

/*
 * i2c_if.h —— I2C 服务契约（HDI）
 *
 * transfer 必须支持"写后读"（repeated start），否则 SHT30 这类器件无法工作。
 * 这一条写在契约里而不是驱动里：它是控制器的能力，不是某个器件的要求。
 */

#ifndef HDF_I2C_IF_H
#define HDF_I2C_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 总线级 @isr 禁止 @life 调用期 bus 须 READY 且持引用 */
typedef struct {
    int (*transfer)(hdf_device_t bus, uint16_t addr7,
                    const uint8_t *tx, size_t txlen,
                    uint8_t *rx, size_t rxlen, uint32_t timeout_us);
    int (*probe)(hdf_device_t bus, uint16_t addr7, uint32_t timeout_us);
} i2c_ops_t;

/* 控制器级能力位 */
#define HDF_I2C_CAP_10BIT       (1u << 0)   /* 10 位从地址 */
#define HDF_I2C_CAP_REPEATED    (1u << 1)   /* 写后读（repeated start） */
#define HDF_I2C_CAP_PROBE       (1u << 2)   /* 支持纯地址探测 */
#define HDF_I2C_CAP_CLK_STRETCH (1u << 3)

/* I2C 控制器配置（board yaml 的 cfg 段） */
typedef struct {
    uint32_t speed_hz;       /* 100000 / 400000 */
} hdf_i2c_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_I2C_IF_H */
