/*
 * hdf_internal.h —— 驱动子系统内部接口（**不属于公共 API**）
 *
 * 规则（见 01-编码规范 §5）：
 *   - 只有 driver/ 子树与 tests 可以 include 本文件
 *   - 芯片适配（controller/）不 include 本文件，只 include 公开的 driver_pal.h
 *   - components/ 与 apps/ 一律 include 公共的 driver_framework.h
 *   - 违反由 check_deps.py 的 R2 拦截
 *
 * V0.5：本文件从 framework/core/ 留在原位（路径不变），但内容分层了 ——
 * 框架内部声明在这里，OS 能力一律从 drv_osal.h 取（不再直接 include osal.h）。
 */

#ifndef HDF_INTERNAL_H
#define HDF_INTERNAL_H

#include <stddef.h>        /* size_t：LL 接口签名需要，不能靠伞头传递包含 */

#include "driver_framework.h"   /* 框架公开面：设备模型 / 生命周期 / Host */
#include "driver_pal.h"         /* PAL 契约：7 组 *_ll_ops_t + hdf_mcu_init */
#include "drv_osal.h"           /* 驱动侧 OSAL：唯一允许的 OS 能力入口（H1） */

/* 注册表容量：MVP 够用；满了返回 HDF_E_NOMEM，不静默丢弃 */
#define HDF_MAX_DRIVERS 32
#define HDF_MAX_DEVICES 32
#define HDF_MAX_HOSTS   8     /* 一类控制器一个 host（V0.4 W3） */

/* ─────────── 三张表的内部接口（V0.5 按表拆文件后新增）───────────
 *
 * 拆分位置：driver/driver_registry.c、device/device_registry.c、host/host_registry.c。
 * 每张表只导出"另一张表确实要用"的那几个函数，其余（槽位数组、默认 host 实例）
 * 一律 static —— 内部头不是"什么都能放"的口袋。
 */
const hdf_driver_entry_t *hdf_driver_find(const char *name);      /* driver/  */

int                     hdf_desc_add(const hdf_device_desc_t *desc, const hdf_host_t *host);
void                    hdf_desc_truncate(uint32_t count);        /* host 注册失败回滚用 */
uint32_t                hdf_desc_slot_count(void);                /* device/  */
const hdf_device_desc_t *hdf_desc_slot_get(uint32_t idx, const hdf_host_t **host_out);
const hdf_host_t        *hdf_desc_host_of(const hdf_device_desc_t *desc);

const hdf_host_t        *hdf_default_host(void);                  /* host/    */

/* 设备对象池（device/）：按 desc 取槽位，供 probe 使用 */
struct hdf_device *hdf_device_alloc(const hdf_device_desc_t *desc);
void               hdf_device_free(struct hdf_device *dev);
struct hdf_device *hdf_device_pool_index(uint32_t idx);   /* devmgr 的 deinit 用 */

/* 带 host 上下文的 probe：devmgr 用；公开的 hdf_device_probe() 会自己查归属 */
int hdf_device_probe_in_host(const hdf_device_desc_t *desc, const hdf_host_t *host);

/* 槽位遍历（device_tree.c 查找用）：容量很小，线性扫描比维护索引可靠 */
struct hdf_device *hdf_device_pool_first(void);
struct hdf_device *hdf_device_pool_next(struct hdf_device *cur);
uint8_t            hdf_device_is_used(const struct hdf_device *d);

/* 清表（hdf_registry_reset 调）：三张表各清各的，顺序无关 */
void hdf_driver_registry_reset(void);
void hdf_desc_registry_reset(void);
void hdf_device_pool_reset(void);
void hdf_host_registry_reset(void);

/* 7 组 LL 契约（gpio/i2c/uart/spi/pwm/adc/flash）在 pal/include/driver_pal.h。
 * 芯片侧只 include 那个头；本头只留框架内部的东西（注册表、槽位、bus、驱动入口）。 */




/* ─────────── host（PC）I2C：仅用于 native 测试 ─────────── */

typedef int (*host_i2c_fake_fn)(uint16_t addr, const uint8_t *tx, size_t txlen,
                                uint8_t *rx, size_t rxlen);

void hdf_host_i2c_reset(void);
void hdf_host_i2c_set_fake(host_i2c_fake_fn fn);
void hdf_host_i2c_fail_next(int n);      /* 注入总线错误（NACK/仲裁丢失） */
uint32_t hdf_host_i2c_transfers(void);   /* 事务计数，用于断言重试次数 */

/* ─────────── host（PC）GPIO 实现：仅用于 native 测试 ─────────── */

int     hdf_host_gpio_init(void);            /* 绑定内存版 LL，返回 HDF_OK */
uint8_t hdf_host_gpio_peek(uint16_t pin);    /* 直接读引脚电平，供断言使用 */
void    hdf_host_gpio_reset(void);           /* 清空所有引脚状态 */

/* ─────────── host（PC）Flash：仅用于 native 测试 ─────────── */

void    hdf_host_flash_reset(void);            /* 介质清零到 0xFF（模拟新片） */
uint8_t hdf_host_flash_peek(uint32_t off);     /* 直读介质字节，供断言使用 */
int     hdf_bring_host_flash(void);            /* 绑定 host 版 flash LL */

/*
 * 故障注入（V0.6 升到 adapter 层，flash_core.c 实现）：任何 flash LL 自动获得。
 * 只清"注入计数"，不清介质 —— 介质由 hdf_host_flash_reset 负责。
 */
void    hdf_flash_fail_next(int n);            /* 注入写/擦失败，模拟掉电 */
/** @brief 截断写注入：第 nth 次 write 只落 cut_at 字节后返回失败 */
void    hdf_flash_set_torn(uint32_t nth, size_t cut_at);
void    hdf_flash_fault_reset(void);

/* ─────────── 驱动入口（各驱动文件导出，供显式注册）─────────── */

extern const hdf_driver_entry_t hdf_driver_gpio_pin;   /* platform/gpio_core.c */
extern const hdf_driver_entry_t hdf_driver_led;        /* peripheral/led.c    */
extern const hdf_driver_entry_t hdf_driver_flash;      /* platform/flash_core.c */
extern const hdf_driver_entry_t hdf_driver_i2c_bus;    /* platform/i2c_core.c */
extern const hdf_driver_entry_t hdf_driver_sht30;      /* peripheral/sensor/sht30.c */
extern const hdf_driver_entry_t hdf_driver_uart;       /* platform/uart_core.c */
extern const hdf_driver_entry_t hdf_driver_spi_bus;    /* platform/spi_core.c */
extern const hdf_driver_entry_t hdf_driver_pwm;        /* platform/pwm_core.c */
extern const hdf_driver_entry_t hdf_driver_adc;        /* platform/adc_core.c */

/* ═══════════════════════════ V0.2 · 外设框架 ═══════════════════════════
 *
 * 三条硬约束（立项报告 §4.1）：
 *   B1 驱动只认 ops，不认 MCU
 *   B2 每个 ops 都有 mock 实现，且与真实驱动共用同一套用例
 *   B3 能力位声明（hdf.h 的 HDF_*_CAP_*）
 */

/* ─────────── 统一总线对象（platform/hdf_bus.c）───────────
 *
 * 为什么收口：
 *   原来 gpio_core / i2c_core 各自维护 LL 绑定与互斥量，新增 uart/spi/pwm/adc
 *   时每个 core 都会再抄一遍"锁 + 重试 + 计数"。抄到第 5 份必然漂移。
 *
 * 分工：
 *   hdf_bus      —— 对象池、锁、统计、LL 绑定（只做这些，不懂业务语义）
 *   *_core.c     —— 事务语义、参数校验、错误映射、能力位
 *   mcu/<mcu>_ll.c —— 只碰寄存器
 */
#define HDF_BUS_MAX 8

typedef struct {
    const char   *name;        /* 诊断名，通常取设备路径 */
    const char   *kind;        /* HDF_IFACE_* */
    drv_mutex_t   lock;        /* 驱动侧 OSAL 的互斥量（V0.5：不再直接拿 osal_mutex_t） */
    uint8_t       lock_mem[256];
    const void   *ll;
    void         *hw;
    uint32_t      speed;       /* 波特率/Hz/采样率，语义按 kind */
    uint32_t      xfer_cnt;
    uint32_t      err_cnt;
    uint32_t      caps;
    uint8_t       used;
} hdf_bus_t;

/* 全表复位（仅单测；生产代码不得调用） */
void       hdf_bus_reset(void);

/* 取一个总线对象并建锁；满/参数错返回 NULL */
hdf_bus_t *hdf_bus_alloc(const char *name, const char *kind, uint32_t speed);
void       hdf_bus_free(hdf_bus_t *bus);

/* 绑定 LL 实现（须在 hdf_init 之前）；同一总线重复绑定视为错误 */
int hdf_bus_bind_ll(hdf_bus_t *bus, const void *ll, void *hw);

/* 全局 LL 绑定表：一种 kind 一份（全系统只有一个 GPIO 控制器实例的假设，
   与现状一致；多实例需求出现时改为按总线名索引，接口不变） */
int         hdf_ll_bind(const char *kind, const void *ll, void *hw);
const void *hdf_ll_get(const char *kind, void **hw_out);

int      hdf_bus_lock(hdf_bus_t *bus, uint32_t timeout_us);
int      hdf_bus_unlock(hdf_bus_t *bus);
void     hdf_bus_on_xfer(hdf_bus_t *bus, int rc);
uint32_t hdf_bus_caps(const hdf_bus_t *bus);
void     hdf_bus_set_caps(hdf_bus_t *bus, uint32_t caps);



/* ─────────── host（PC）后端：仅 native / freertos_posix ───────────
 *
 * 这些不是"测试专用代码"：它们是 native 目标下的**真实后端**（内存寄存器模型），
 * 上板时换成 stm32f4_*_ll.c。断言由此可以同时跑两种后端（B2）。
 */

/* UART：写进环形缓冲，读从注入的 RX 队列取 */
void     hdf_host_uart_reset(void);
int      hdf_host_uart_inject_rx(const void *buf, size_t len);   /* 模拟对端发来数据 */
uint32_t hdf_host_uart_tx_len(void);
size_t   hdf_host_uart_tx_copy(void *buf, size_t cap);
void     hdf_host_uart_fail_next(int n);
uint32_t hdf_host_uart_baud(void);
int      hdf_bring_host_uart(void);   /* 只用于单测：绑定 host UART 后端 */

/* SPI：全双工，rx 由 mock 模型或默认 0xFF 填充 */
void     hdf_host_spi_reset(void);
uint32_t hdf_host_spi_xfers(void);
uint32_t hdf_host_spi_cs_changes(void);
int      hdf_host_spi_last_cs(void);
void     hdf_host_spi_fail_next(int n);

/* PWM：寄存器镜像可读回 */
void     hdf_host_pwm_reset(void);
uint32_t hdf_host_pwm_freq(uint8_t ch);
uint16_t hdf_host_pwm_duty(uint8_t ch);
uint8_t  hdf_host_pwm_enabled(uint8_t ch);
uint8_t  hdf_host_pwm_inverted(uint8_t ch);
void     hdf_host_pwm_fail_next(int n);

/* ADC：可设每通道原始值 */
void     hdf_host_adc_reset(void);
void     hdf_host_adc_set_raw(uint8_t ch, uint16_t raw);
uint32_t hdf_host_adc_reads(void);
void     hdf_host_adc_fail_next(int n);

/* 帧参数回读（断言 config 真的下发到控制器，而不是只改了自己的一份拷贝） */
uint32_t hdf_host_uart_databits(void);
uint32_t hdf_host_uart_stopbits(void);
uint32_t hdf_host_spi_speed(void);
uint32_t hdf_host_spi_mode(void);

/* 单测用：把 host 后端绑成当前 LL（生产路径由 hdf_mcu_init 完成） */
int hdf_bring_host_uart(void);
int hdf_bring_host_spi(void);
int hdf_bring_host_pwm(void);
int hdf_bring_host_adc(void);

/* ─────────── 统一 mock 层（platform/mock/hdf_mock.c）───────────
 *
 * 目标不是"再写一套假器件"，而是让 6 类外设**共用**同一套注入与断言手段：
 *   记录每次事务（type/addr/tx/rx/rc）→ 断言时序与字节流
 *   fail_next → 断言重试次数与错误映射
 *   器件模型注册 → 同一套用例既能驱动真实后端，也能驱动 mock
 *
 * 裁剪方式由**构建选文件**实现（不定义宏）：CMake 只对 native / freertos_posix
 * 收 platform/mock 下的 .c，上板目标根本不编它 —— 比 #ifdef 更早生效，也少一处开关。
 */
#define HDF_MOCK_I2C   0
#define HDF_MOCK_SPI   1
#define HDF_MOCK_UART  2
#define HDF_MOCK_ADC   3
#define HDF_MOCK_KIND_N 4

/* 统一处理器：kind 决定 tx/rx 的语义（I2C 用 addr，其余 addr 忽略） */
typedef int (*hdf_mock_handler_t)(int kind, uint16_t addr,
                                  const uint8_t *tx, size_t txlen,
                                  uint8_t *rx, size_t rxlen, void *ctx);

#define HDF_MOCK_LOG_MAX 16

typedef struct {
    int      kind;
    uint16_t addr;
    int      rc;
    uint16_t txlen;
    uint16_t rxlen;
    uint8_t  tx[8];
    uint8_t  rx[8];
} hdf_mock_rec_t;

void     hdf_mock_reset(void);
int      hdf_mock_attach(int kind, uint16_t addr, hdf_mock_handler_t fn, void *ctx);
int      hdf_mock_detach(int kind, uint16_t addr);
void     hdf_mock_fail_next(int kind, int n, int err);
uint32_t hdf_mock_xfers(int kind);
uint32_t hdf_mock_log_count(int kind);
const hdf_mock_rec_t *hdf_mock_log_at(int kind, uint32_t idx);

/* host LL 的落点：先看注入失败，再找模型，最后默认应答 */
int hdf_mock_dispatch(int kind, uint16_t addr,
                      const uint8_t *tx, size_t txlen,
                      uint8_t *rx, size_t rxlen);

#endif /* HDF_INTERNAL_H */
