/**
 * @file version.h
 * @brief HDI 接口版本（单一来源，对应 OH 的 drivers/interface/periph/v1_0）
 * @ingroup group_hdf_core
 */

/*
 * version.h —— HDI 接口版本（单一来源，对应 OH 的 drivers/interface/periph/v1_0）
 *
 * 规矩（R4）：ABI 数值只在本文件定义。`hdf_service_check()` 与各驱动 init()
 * 里报的 abi 必须取自这里，不许在驱动里写裸数字 —— 两处数字必然有一处忘记改，
 * 而版本号写错的后果是"校验通过但结构体布局已变"，比直接失败危险。
 *
 * 为什么不做多版本并存（D-V5-8）：全量同编、单地址空间，v1_0 与 v1_1 同时存在
 * 只是给自己制造兼容分支。接口变了就整体升级，回滚靠版本控制。
 *
 * V0.6（W3）：补"破坏性变更"的判定与升版规则，收口契约演进的判定标准：
 *
 *   【破坏性变更】满足任一即判破坏性，必须 HDF_HDI_VERSION_MAJOR +1：
 *     1. 改动任意 *_ops_t / *_cfg_t 结构体的字段布局（增删改字段、改字段类型）
 *     2. 改动任意 ops 函数的签名（参数个数/类型/返回语义）
 *     3. 删除或改名任意服务类型字符串（HDF_IFACE_*）
 *
 *   【非破坏性变更】只 HDF_HDI_VERSION_MINOR +1：
 *     1. 新增一个 HDF_ABI_*（新外设类）
 *     2. 新增能力位（HDF_*_CAP_*）
 *     3. 错误码表新增条目（不改变既有值的语义）
 *
 *   【不改版本】纯文档/注释修订，不碰 ABI 数值。
 *
 * 判定由 tools/check_hdi.py 的 --abi 扫描辅助，但最终以人工评审为准：
 * 脚本能拦"漏改 version.h 里的 abi 数字"，拦不住"改了结构体却忘了它算破坏性"。
 */

#ifndef HDF_HDI_VERSION_H
#define HDF_HDI_VERSION_H

/* 驱动子系统 HDI 版本：major<<16 | minor<<8 | patch */
#define HDF_HDI_VERSION_MAJOR 1u
#define HDF_HDI_VERSION_MINOR 0u
#define HDF_HDI_VERSION_PATCH 0u

/* 各外设类的服务 ABI（不进 bit 位，单独编号便于逐类演进） */
#define HDF_ABI_GPIO     1
#define HDF_ABI_I2C      1
#define HDF_ABI_SPI      1
#define HDF_ABI_UART     1
#define HDF_ABI_FLASH    1
#define HDF_ABI_PWM      1
#define HDF_ABI_ADC      1
#define HDF_ABI_SENSOR   1
#define HDF_ABI_LED      1
#define HDF_ABI_DISPLAY  1
#define HDF_ABI_AUDIO    1

/* 服务类型字符串（服务发现用）。与 hdf_device.service_type 比较，必须字面一致。 */
#define HDF_IFACE_GPIO    "gpio"
#define HDF_IFACE_I2C     "i2c"
#define HDF_IFACE_SPI     "spi"
#define HDF_IFACE_UART    "uart"
#define HDF_IFACE_FLASH   "flash"
#define HDF_IFACE_PWM     "pwm"
#define HDF_IFACE_ADC     "adc"
#define HDF_IFACE_SENSOR  "sensor"
#define HDF_IFACE_LED     "led"
#define HDF_IFACE_DISPLAY "display"
#define HDF_IFACE_AUDIO   "audio"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif /* HDF_HDI_VERSION_H */
