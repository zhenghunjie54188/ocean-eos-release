/**
 * @file driver_pal.h
 * @brief 芯片抽象契约（PAL，对应 OH 的 platform 驱动接口）
 * @ingroup group_driver_fw
 */

/*
 * driver_pal.h —— 芯片抽象契约（PAL，对应 OH 的 platform 驱动接口）
 *
 * 这一层回答一个问题：**一颗没见过的 MCU，怎么接进驱动子系统？**
 *
 * 回答方式就是下面 7 组结构体。芯片侧（driver/controller/<soc>/）只实现这些
 * 函数指针，不 include 框架内部头、不碰注册表、不认识 device/service/host。
 *
 * V0.6：flash 归位四层（D-V6-06）——补上第 7 组 flash_ll_ops_t，消除
 * "flash 绕过 adapter 直连 HDI"的层级不一致。现在 7 类外设全部走
 * HDI → core → PAL → controller 四层。
 *
 * 契约约束（三条，实现方必须遵守）：
 *   1. 允许忙等（同步寄存器操作），**不得**调用任何可能阻塞的 OS API
 *   2. 不得分配内存（没有 _sbrk 可用，也用不上）
 *   3. 出错返回 HDF_E_*，不要返回裸 errno
 *
 * 依赖方向：
 *   controller/<soc>/ 下的 *_ll.c  →  driver_pal.h（仅此一个头）
 *   adapter/platform 下各文件  →  driver_pal.h + hdf_internal.h
 *   peripheral / components  →  driver_framework.h（不得碰 pal 与 internal）
 */

#ifndef DRIVER_PAL_H
#define DRIVER_PAL_H

#include <stddef.h>
#include <stdint.h>

#include "hdf_types.h"           /* HDF_E_* / 引脚编码：契约要用的公共类型 */
#include "gpio_if.h"             /* HDF_GPIO_CAP_* 等能力位在类契约里 */
#include "i2c_if.h"
#include "spi_if.h"
#include "uart_if.h"
#include "pwm_if.h"
#include "adc_if.h"
#include "flash_if.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ─────────── GPIO ─────────── */

typedef struct {
    int (*set_dir)(void *hw, uint16_t pin, uint8_t out);
    int (*write)(void *hw, uint16_t pin, uint8_t level);
    int (*read)(void *hw, uint16_t pin, uint8_t *level);
    int (*set_pull)(void *hw, uint16_t pin, uint8_t pull);
    uint32_t caps;             /* HDF_GPIO_CAP_*：能力位由最底层声明，core 只转达 */
} gpio_ll_ops_t;

/* 绑定 LL 实现；必须在 hdf_init() 之前调用 */
int                  hdf_gpio_set_ll(const gpio_ll_ops_t *ll, void *hw);
const gpio_ll_ops_t *hdf_gpio_ll_get(void **hw_out);

/* ─────────── I2C ─────────── */

/* transfer 必须支持"写后读"（repeated start），否则 SHT30 这类器件无法工作 */
typedef struct {
    int (*init)(void *hw, uint32_t speed_hz);
    int (*transfer)(void *hw, uint16_t addr7, const uint8_t *tx, size_t txlen,
                    uint8_t *rx, size_t rxlen, uint32_t timeout_us);
    uint32_t caps;             /* HDF_I2C_CAP_* */
} i2c_ll_ops_t;

int                  hdf_i2c_set_ll(const i2c_ll_ops_t *ll, void *hw);
const i2c_ll_ops_t  *hdf_i2c_ll_get(void **hw_out);

/* ─────────── UART ─────────── */

typedef struct {
    int (*init)(void *hw, uint32_t baud, uint8_t databits, uint8_t parity, uint8_t stopbits);
    int (*write)(void *hw, const void *buf, size_t len, uint32_t timeout_us);
    int (*read)(void *hw, void *buf, size_t len, uint32_t timeout_us, size_t *got);
    int (*flush)(void *hw);
    uint32_t caps;             /* HDF_UART_CAP_* */
} uart_ll_ops_t;

int                  hdf_uart_set_ll(const uart_ll_ops_t *ll, void *hw);
const uart_ll_ops_t *hdf_uart_ll_get(void **hw_out);

/* ─────────── SPI ─────────── */

typedef struct {
    int (*init)(void *hw, uint32_t speed_hz, uint8_t mode);
    int (*transfer)(void *hw, const uint8_t *tx, uint8_t *rx, size_t len, uint32_t timeout_us);
    int (*cs)(void *hw, uint8_t level);
    uint32_t caps;             /* HDF_SPI_CAP_* */
} spi_ll_ops_t;

int                  hdf_spi_set_ll(const spi_ll_ops_t *ll, void *hw);
const spi_ll_ops_t  *hdf_spi_ll_get(void **hw_out);

/* ─────────── PWM ─────────── */

typedef struct {
    int (*init)(void *hw, uint8_t channel, uint32_t freq_hz, uint16_t duty_permille);
    int (*set)(void *hw, uint8_t channel, uint32_t freq_hz, uint16_t duty_permille);
    int (*enable)(void *hw, uint8_t channel, uint8_t en);
    int (*polarity)(void *hw, uint8_t channel, uint8_t invert);
    uint32_t caps;             /* HDF_PWM_CAP_* */
} pwm_ll_ops_t;

int                  hdf_pwm_set_ll(const pwm_ll_ops_t *ll, void *hw);
const pwm_ll_ops_t  *hdf_pwm_ll_get(void **hw_out);

/* ─────────── ADC ─────────── */

typedef struct {
    int (*init)(void *hw, uint8_t channel, uint8_t resolution_bits);
    int (*read_raw)(void *hw, uint8_t channel, uint16_t *raw);
    uint32_t caps;             /* HDF_ADC_CAP_* */
} adc_ll_ops_t;

int                  hdf_adc_set_ll(const adc_ll_ops_t *ll, void *hw);
const adc_ll_ops_t  *hdf_adc_ll_get(void **hw_out);

/* ─────────── FLASH ─────────── */

/*
 * flash 是"片上存储"，不是总线器件：没有 init/传输，只有分区内读写擦。
 * off 是相对本控制器可寻址空间起始的偏移，由 core 叠加分区 base 后再下传。
 * 契约约束与上面 6 组一致：忙等、不分配内存、返回 HDF_E_*。
 *   read/write/erase 的越界、扇区对齐、NOR 1→0 约束都由 core 统一校验后
 *   才落到本层；本层只需按 off/len 真实读写，别自作主张补语义。
 */
typedef struct {
    int      (*read)(void *hw, uint32_t off, void *buf, size_t len);
    int      (*write)(void *hw, uint32_t off, const void *buf, size_t len);
    int      (*erase)(void *hw, uint32_t off, size_t len);
    uint32_t (*size)(void *hw);         /* 控制器可寻址总大小，字节 */
    uint32_t (*erase_size)(void *hw);   /* 扇区大小，字节；必须 2 的幂 */
    uint32_t caps;                      /* HDF_FLASH_CAP_* */
} flash_ll_ops_t;

int                  hdf_flash_set_ll(const flash_ll_ops_t *ll, void *hw);
const flash_ll_ops_t *hdf_flash_ll_get(void **hw_out);

/* ─────────── 平台初始化钩子 ─────────── */

/*
 * 由 controller/<soc>/ 提供，hdf_init() 在最开始调一次：
 * 准备时钟、绑定 LL、必要的引脚复用。
 *
 * 这是"换 MCU 只改 controller/ 目录"能成立的最后一环 —— 否则没人知道该绑哪份 LL。
 * 新增一颗 MCU 时若忘了实现它，链接期就会缺符号（这是有意的：
 * 静默回退到默认实现会让"根本没接上"看起来像"接上了"）。
 */
int hdf_mcu_init(void);

#ifdef __cplusplus
}
#endif

#endif /* DRIVER_PAL_H */
