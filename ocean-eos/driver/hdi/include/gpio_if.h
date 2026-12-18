/**
 * @file gpio_if.h
 * @brief GPIO 服务契约（HDI）
 * @ingroup group_hdf_gpio
 */

/*
 * gpio_if.h —— GPIO 服务契约（HDI）
 *
 * 只有结构体与常量，零实现：实现分两层
 *   driver/adapter/platform/gpio_core.c  事务语义（参数校验、错误映射、能力位）
 *   driver/controller/<soc>/<soc>_gpio_ll.c  寄存器
 * 器件驱动只认这里的 ops，不认 MCU（H4）。
 */

#ifndef HDF_GPIO_IF_H
#define HDF_GPIO_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 器件级 @isr 禁止 @life 调用期 dev 须 READY 且持引用 */
typedef struct {
    int (*config)(hdf_device_t dev, uint8_t mode, uint8_t pull);
    int (*write)(hdf_device_t dev, uint8_t level);
    int (*read)(hdf_device_t dev, uint8_t *level);
    int (*toggle)(hdf_device_t dev);
} gpio_ops_t;

/* GPIO 模式/上下拉 */
#define HDF_GPIO_IN         0
#define HDF_GPIO_OUT        1
#define HDF_GPIO_PULL_NONE  0
#define HDF_GPIO_PULL_UP    1
#define HDF_GPIO_PULL_DOWN  2

/* 引脚级能力位（由最底层声明，core 只转达） */
#define HDF_GPIO_CAP_IRQ        (1u << 0)   /* 支持中断上报 */
#define HDF_GPIO_CAP_PULL       (1u << 1)   /* 支持软件上下拉 */
#define HDF_GPIO_CAP_OPEN_DRAIN (1u << 2)

/* GPIO 引脚设备配置（对应 board yaml 的 cfg 段，由 gen_board.py 生成） */
typedef struct {
    uint16_t pin;            /* HDF_PIN('E', 0) */
    uint8_t  mode;           /* HDF_GPIO_IN / HDF_GPIO_OUT */
    uint8_t  pull;           /* HDF_GPIO_PULL_* */
} hdf_gpio_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_GPIO_IF_H */
