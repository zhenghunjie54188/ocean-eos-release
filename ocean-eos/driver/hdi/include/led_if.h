/**
 * @file led_if.h
 * @brief LED 服务契约（HDI，器件类）
 * @ingroup group_hdf_led
 */

/*
 * led_if.h —— LED 服务契约（HDI，器件类）
 *
 * 存在的理由和 sensor_if.h 一样：验证"器件驱动依赖另一个服务接口"（H4）——
 * led.c 只通过 gpio_ops_t 点灯，不碰寄存器。
 */

#ifndef HDF_LED_IF_H
#define HDF_LED_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 器件级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*on)(hdf_device_t dev);
    int (*off)(hdf_device_t dev);
    int (*toggle)(hdf_device_t dev);
    int (*is_on)(hdf_device_t dev, uint8_t *on);
} led_ops_t;

/* LED 驱动私有配置（对应 board yaml 的 cfg 段） */
typedef struct {
    const char *gpio_role;   /* 依赖的 GPIO 设备角色，如 "led.run" */
    uint8_t     active_low;  /* 1 = 低电平点亮 */
} led_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_LED_IF_H */
