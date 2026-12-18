/**
 * @file display_if.h
 * @brief 显示服务契约（HDI，器件类）
 * @ingroup group_hdf_display
 */

/*
 * display_if.h —— 显示服务契约（HDI，器件类）
 *
 * V0.5 只有契约没有实现：上板无屏，且显示驱动是 L4 组件的典型宿主。
 * 保留在 hdi/ 里是因为"契约先行"——先定 ops，将来加屏不必改框架。
 */

#ifndef HDF_DISPLAY_IF_H
#define HDF_DISPLAY_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 器件级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*init)(hdf_device_t dev);
    int (*fill)(hdf_device_t dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
    int (*blit)(hdf_device_t dev, uint16_t x, uint16_t y, uint16_t w, uint16_t h, const void *data);
    int (*backlight)(hdf_device_t dev, uint8_t level);
} display_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_DISPLAY_IF_H */
