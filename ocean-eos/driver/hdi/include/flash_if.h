/**
 * @file flash_if.h
 * @brief Flash 分区访问契约（HDI）
 * @ingroup group_hdf_flash
 */

/*
 * flash_if.h —— Flash 分区访问契约（HDI）
 *
 * 只暴露"分区内偏移"的读写擦，不暴露芯片物理地址：分区表由 board 侧给出，
 * 上层拿到的是一个设备句柄，换 Flash 型号不该改上层代码。
 */

#ifndef HDF_FLASH_IF_H
#define HDF_FLASH_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Flash 控制器级能力位（由最底层 LL 声明，core 只转达） */
#define HDF_FLASH_CAP_ERASE     (1u << 0)   /* 支持整扇区擦除 */

/*
 * flash_ops_t —— 器件级契约（HDI）。
 *
 * 归类（W3 命名规则）：flash 与 gpio/led 同属**器件级**，ops 的第一个参数是
 * hdf_device_t 句柄，**不得**出现 hw 指针 —— hw 是总线级（i2c/spi/uart）才有
 * 的东西。上层拿到的 off 是"分区内偏移"，换 Flash 型号不改上层代码。
 *
 * ISR 安全性：这 5 个 ops 全部**禁止**在 ISR 中调用（可能阻塞/擦除耗时长），
 * 由调用方保证在任务上下文使用。
 * 句柄生命周期：调用期间 dev 必须处于 READY 状态（hdf_device_get* 持引用）。
 *
 * @kind 器件级 @isr 禁止 @life 调用期 dev 须 READY 且持引用
 */
typedef struct {
    int (*read)(hdf_device_t dev, uint32_t off, void *buf, size_t len);
    int (*write)(hdf_device_t dev, uint32_t off, const void *buf, size_t len);
    int (*erase)(hdf_device_t dev, uint32_t off, size_t len);
    uint32_t (*size)(hdf_device_t dev);
    uint32_t (*erase_size)(hdf_device_t dev);
} flash_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_FLASH_IF_H */
