/**
 * @file spi_if.h
 * @brief SPI 服务契约（HDI）
 * @ingroup group_hdf_spi
 */

/*
 * spi_if.h —— SPI 服务契约（HDI）
 *
 * cs() 单独给出而不是塞进 transfer：软件 CS 的时序（片选到首字节的建立时间）
 * 是器件级要求，框架不能替器件决定。
 */

#ifndef HDF_SPI_IF_H
#define HDF_SPI_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 总线级 @isr 禁止 @life 调用期 bus 须 READY 且持引用 */
typedef struct {
    int (*transfer)(hdf_device_t bus, const uint8_t *tx, uint8_t *rx,
                    size_t len, uint32_t timeout_us);
    int (*cs)(hdf_device_t bus, uint8_t level);
} spi_ops_t;

/* 控制器级能力位 */
#define HDF_SPI_CAP_CS_SW      (1u << 0)   /* 软件控制 CS */
#define HDF_SPI_CAP_CS_HW      (1u << 1)   /* 硬件自动 CS */
#define HDF_SPI_CAP_3WIRE      (1u << 2)   /* 半双工三线 */
#define HDF_SPI_CAP_LSB_FIRST  (1u << 3)
#define HDF_SPI_CAP_LOOPBACK   (1u << 4)   /* 回环自测 */

/* SPI 控制器配置（board yaml 的 cfg 段） */
typedef struct {
    uint32_t speed_hz;       /* 0 = 默认 1 MHz */
    uint8_t  mode;           /* CPOL/CPHA 组合 0..3 */
    uint8_t  cs_pin;         /* 软件 CS 引脚；0xFF = 硬件自动 CS */
} hdf_spi_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_SPI_IF_H */
