/**
 * @file uart_if.h
 * @brief UART 服务契约（HDI）
 * @ingroup group_hdf_uart
 */

/*
 * uart_if.h —— UART 服务契约（HDI）
 */

#ifndef HDF_UART_IF_H
#define HDF_UART_IF_H

#include "hdf_types.h"
#include "version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* @kind 总线级 @isr 禁止 @life 调用期 bus 须 READY 且持引用 */
typedef struct {
    int (*write)(hdf_device_t dev, const void *buf, size_t len, uint32_t timeout_us);
    int (*read)(hdf_device_t dev, void *buf, size_t len, uint32_t timeout_us, size_t *got);
    int (*config)(hdf_device_t dev, uint32_t baud, uint8_t databits,
                  uint8_t parity, uint8_t stopbits);
} uart_ops_t;

/* 控制器级能力位 */
#define HDF_UART_CAP_5BIT      (1u << 0)
#define HDF_UART_CAP_6BIT      (1u << 1)
#define HDF_UART_CAP_7BIT      (1u << 2)
#define HDF_UART_CAP_8BIT      (1u << 3)
#define HDF_UART_CAP_PARITY    (1u << 4)
#define HDF_UART_CAP_2STOP     (1u << 5)
#define HDF_UART_CAP_FLOW      (1u << 6)   /* 硬件流控 */
#define HDF_UART_CAP_RX_IRQ    (1u << 7)   /* 接收中断/回调 */

/* UART 控制器配置（board yaml 的 cfg 段） */
typedef struct {
    uint32_t baud;           /* 0 = 默认 115200 */
    uint8_t  databits;       /* 5..8，0 = 默认 8 */
    uint8_t  parity;         /* 0=无 1=奇 2=偶 */
    uint8_t  stopbits;       /* 1 / 2，0 = 默认 1 */
} hdf_uart_cfg_t;

#ifdef __cplusplus
}
#endif

#endif /* HDF_UART_IF_H */
