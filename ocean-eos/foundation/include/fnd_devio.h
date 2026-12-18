/**
 * @file fnd_devio.h
 * @brief 面向角色的设备操作薄封装
 * @ingroup group_fnd_hw
 */

/*
 * fnd_devio.h —— 面向角色的设备操作薄封装
 *
 * 为什么需要：
 *   HDF 的 ops 签名是 `int (*on)(hdf_device_t dev)`，调用时需要设备句柄；
 *   而应用层被禁止 include hdf/（R3），拿不到也不该持有 hdf_device_t。
 *
 * 解法：Foundation 做一次薄封装——应用只拿 fnd_dev_t（不透明）并调用
 *   fnd_led_toggle(dev) 这类函数，句柄类型始终不暴露给上层。
 *
 * 代价：每新增一种器件接口，这里要加 2–4 行。这是分层必须支付的税，
 * 换来的是 apps/ 里零 hdf 类型、零 #ifdef。
 */

#ifndef FND_DEVIO_H
#define FND_DEVIO_H

#include <stdint.h>

#include "fnd_err.h"
#include "fnd_devmgr.h"

#ifdef __cplusplus
extern "C" {
#endif

/* —— LED（HDF_IFACE_LED）—— */
int fnd_led_on(fnd_dev_t dev);
int fnd_led_off(fnd_dev_t dev);
int fnd_led_toggle(fnd_dev_t dev);
int fnd_led_is_on(fnd_dev_t dev, uint8_t *on);

/* —— 传感器（HDF_IFACE_SENSOR）—— */
int fnd_sensor_read(fnd_dev_t dev, float *temp_c, float *rh);

/* —— GPIO（HDF_IFACE_GPIO）—— */
int fnd_gpio_write(fnd_dev_t dev, uint8_t level);
int fnd_gpio_read(fnd_dev_t dev, uint8_t *level);
int fnd_gpio_toggle(fnd_dev_t dev);

#ifdef __cplusplus
}
#endif

#endif /* FND_DEVIO_H */
