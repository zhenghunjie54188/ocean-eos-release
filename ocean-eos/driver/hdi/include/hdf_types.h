/**
 * @file hdf_types.h
 * @brief 驱动子系统的公共类型与约定（HDI 契约的基座）
 * @ingroup group_hdf_core
 */

/*
 * hdf_types.h —— 驱动子系统的公共类型与约定（HDI 契约的基座）
 *
 * 分层（V0.5 §4.2）：
 *   hdf_types.h        错误码 / 初始化档位 / 引脚编码 / 日志  ← 本文件，无依赖
 *   hdi 下的 *_if.h         每类外设的服务契约（ops + cfg + 能力位）
 *   framework/         设备模型、注册表、Host、manager、service
 *   pal/               芯片抽象契约（*_ll_ops_t）
 *
 * 硬约束（H1）：本文件及其下游**不得** include 任何 RTOS 头。
 * 驱动侧要 OS 能力只能走 driver/adapter/osal/include/drv_osal.h。
 */

#ifndef HDF_TYPES_H
#define HDF_TYPES_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ 错误码（驱动段 -100..-199）============================ */

#define HDF_OK          0
#define HDF_E_INVAL    (-100)
#define HDF_E_NODEV    (-101)   /* 设备不存在 / 未找到角色 */
#define HDF_E_NOOPS    (-102)   /* 服务接口缺失或类型不符 */
#define HDF_E_BUSY     (-103)   /* 总线被占用 / 队列满 */
#define HDF_E_TIMEOUT  (-104)
#define HDF_E_IO       (-105)   /* 总线错误 / 器件无响应 */
#define HDF_E_NOMEM    (-106)
#define HDF_E_UNSUP    (-107)   /* 该控制器/器件不支持此操作 */
#define HDF_E_STATE    (-108)   /* 状态错误（未初始化等） */
#define HDF_E_ABI      (-109)   /* 接口版本不兼容 */

/* ============================ 初始化顺序 ============================ */

#define HDF_INIT_CLOCK      0   /* 时钟、电源、引脚复用 */
#define HDF_INIT_CONTROLLER 1   /* gpio / i2c / spi / uart / adc */
#define HDF_INIT_STORAGE    2   /* flash / eeprom */
#define HDF_INIT_DEVICE     3   /* sensor / display / phy */
#define HDF_INIT_SERVICE    4   /* 网络接口、文件系统挂载 */
#define HDF_INIT_MAX        4

/* ============================ 引脚编码 ============================ */

/* 统一为 (port << 8) | pin，避免三 OS 的类型差异 */
#define HDF_PIN(port_char, pin_no)   ((uint16_t)(((uint16_t)((port_char) - 'A') << 8) | ((pin_no) & 0xFF)))
#define HDF_PIN_PORT(p)              ((uint8_t)(((p) >> 8) & 0xFF))
#define HDF_PIN_NUM(p)               ((uint8_t)((p) & 0xFF))

/* ============================ 设备句柄（不透明）============================ */

/* 服务契约的每个 ops 都以设备句柄为第一个参数，所以在契约层只需要一个
 * 不完整类型。完整定义在 framework/include/driver_framework.h —— 这样
 * hdi/ 不必反向依赖 framework/（依赖方向只有一个：framework → hdi）。 */
typedef struct hdf_device *hdf_device_t;

/* ============================ 设备句柄操作 ============================
 *
 * "怎么拿到句柄"在 hdf_system_if.h（装配期：init / count / get_role）；
 * 这里是"拿到之后怎么用"（运行期）。
 *
 * 为什么放在 hdf_types.h 而不是 framework：系统服务层只允许依赖 HDI，
 * 而 foundation 的 devio/devmgr 天天在用 put / service_check。放在框架头里，
 * 上层就只能越层引用。
 */

/* 归还引用（get/get_role/find_first 拿到时 +1） */
int          hdf_device_put(hdf_device_t dev);

/* 取设备自己的 ops 表（不校验类型，调用方自己知道是什么设备） */
const void  *hdf_device_ops(hdf_device_t dev);

/* 类型安全的服务接口获取：校验 iface_type 与 abi 区间，失败返回 NULL 并打日志 */
const void *hdf_service_check(hdf_device_t dev, const char *iface_type,
                              uint32_t abi_min, uint32_t abi_max);

#define HDF_SERVICE_GET(dev, type, abi_min, abi_max, struct_type)        \
    ((const struct_type *)hdf_service_check((dev), (type), (abi_min), (abi_max)))

/* 该设备声明的能力位；未声明返回 0（能力是可选信息，不报错） */
uint32_t hdf_device_caps(hdf_device_t dev);

/* ============================ ops 契约标注约定（W3）============================
 *
 * 每个 *_if.h 的 *_ops_t 都必须按以下三条标注，由 tools/check_hdi.py 扫描：
 *
 *   1. 归类（@kind）—— 两类，只取其一：
 *      - 器件级：ops 描述"器件语义"（gpio/led/sensor/display/flash）。
 *        第一个参数一律是 hdf_device_t，**不得**出现 hw/寄存器指针。
 *      - 总线级：ops 描述"控制器传输语义"（i2c/spi/uart/pwm/adc）。
 *        仍是 hdf_device_t（bus 句柄），但语义是"在总线上做一次传输"。
 *   2. ISR 安全性（@isr）—— 默认全部**禁止**在 ISR 调用（可能阻塞/耗时）。
 *      若某 ops 明确允许 ISR，单独标注，并由调用方保证非阻塞。
 *   3. 句柄生命周期（@life）—— 调用期间 dev 必须处于 READY 状态且被
 *      hdf_device_get* 持有引用；用完 hdf_device_put 归还。
 */

/* ============================ 日志 ============================ */

#ifndef HDF_LOG_TAG
#define HDF_LOG_TAG "driver"
#endif

/* 由上层（components/log）注入，避免驱动层依赖日志组件。
 *
 * 契约（V0.4 W0 起真正生效）：
 *   1. 驱动侧先 vsnprintf 到 128 B 栈缓冲，再把**已格式化正文**用 "%s" 传给后端；
 *      后端实现只需要自己加标签/级别前缀，不要对正文再做格式解析
 *   2. 后端可以是任意 printf 风格函数（签名不变），因为 va_list 无法转发
 *   3. 未注入后端时自己写 stderr —— 保证"没有日志组件也能看到启动失败原因"
 *   4. 后端不得回调 hdf_log_emit（会无限递归） */
typedef void (*hdf_log_fn)(uint8_t level, const char *tag, const char *fmt, ...);
void hdf_log_set_backend(hdf_log_fn fn);

void hdf_log_emit(uint8_t level, const char *tag, const char *fmt, ...);

#define HDF_LOG_E(fmt, ...)  hdf_log_emit(1, HDF_LOG_TAG, fmt, ##__VA_ARGS__)
#define HDF_LOG_W(fmt, ...)  hdf_log_emit(2, HDF_LOG_TAG, fmt, ##__VA_ARGS__)
#define HDF_LOG_I(fmt, ...)  hdf_log_emit(3, HDF_LOG_TAG, fmt, ##__VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif /* HDF_TYPES_H */
