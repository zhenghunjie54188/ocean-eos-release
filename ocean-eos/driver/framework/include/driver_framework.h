/**
 * @file driver_framework.h
 * @brief 驱动子系统框架对外头
 * @ingroup group_driver_fw
 */

/*
 * driver_framework.h —— 驱动子系统框架对外头
 *
 * 设计约束：
 *   H1 本层**不得** include 任何 OS 头文件，只有通过 drv_osal.h 的薄壳
 *   H2 驱动静态注册，运行期无 malloc
 *   H3 bind() 只解析配置，init() 才碰硬件；bind 失败可回滚
 *   H4 器件驱动只依赖总线服务接口，不直接操作控制器
 *   H5 ISR 处理函数在中断上下文执行，禁止阻塞
 *
 * V0.5 拆分（§4.2）：原 hdf.h 一个文件装了四件事，现在分开
 *   hdi 下的 *_if.h          服务契约（ops/cfg/能力位）—— 第三方只需看这些
 *   driver_framework.h  设备模型 + 生命周期 + 查找 + Host/policy  ← 本文件
 *   pal/driver_pal.h    芯片抽象契约
 *   hdf.h               兼容伞头（旧代码 include 它即可，无需改字面量）
 */

#ifndef DRIVER_FRAMEWORK_H
#define DRIVER_FRAMEWORK_H

#include <stdint.h>
#include <stddef.h>

#include "hdf_types.h"
#include "version.h"
#include "hdf_system_if.h"   /* 装配期契约已独立成 HDI 头（V0.7 还债） */
/* 伞头：框架对外发布的就是"全部服务契约"。逐个 include 只会让使用者背目录。 */
#include "gpio_if.h"
#include "i2c_if.h"
#include "spi_if.h"
#include "uart_if.h"
#include "flash_if.h"
#include "pwm_if.h"
#include "adc_if.h"
#include "sensor_if.h"
#include "led_if.h"
#include "display_if.h"
#include "audio_if.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ 设备与设备描述 ============================ */

/* 由 board/targets/ 下的 yaml 生成的静态表项 */
typedef struct {
    const char *path;        /* "/dev/i2c0/sht30@0x44" */
    const char *driver;      /* 期望的驱动名，用于匹配 */
    const char *bus;         /* 依附的总线设备名（不含 /dev/），如 "i2c0"；可为 NULL */
    const char *role;        /* 角色名，如 "sensor.temp_main"；可为 NULL */
    uint16_t    bus_addr;    /* i2c 从地址 / spi cs 号 */
    uint8_t     init_level;  /* HDF_INIT_* */
    uint8_t     required;    /* 1 = 失败则进安全模式 */
    const void *config;      /* 驱动私有配置结构体指针 */
} hdf_device_desc_t;

/* 设备对象（内部结构，驱动通过 API 访问字段） */
struct hdf_device {
    const hdf_device_desc_t  *desc;
    const struct hdf_driver_entry *driver;
    const void               *service_ops;
    const char               *service_type;
    uint32_t                  service_abi;
    void                     *priv;
    uint32_t                  ref_count;
    uint8_t                   state;
    /* V0.4 W3：所属逻辑 Host。NULL = 未经 host 注册（单测/兼容路径） */
    const struct hdf_host_desc *host;
    uint8_t                   published;   /* 1 = 服务对外发布（受 host policy 决定） */
    /*
     * 能力位（V0.2 新增，照 osal_caps() 的思路）：
     *   驱动在 init() 里声明"这台控制器实际支持哪些模式"，0 = 未声明。
     *   存在的理由：同一个接口在不同 MCU 上支持度不同（UART 是否支持 9bit、
     *   SPI 是否支持硬件 CS）。上层按能力位分支，而不是按 MCU 名 #ifdef。
     *   约定：未声明(0) 视为"只保证接口基本语义"，不得据此推断支持扩展模式。
     */
    uint32_t                  caps;
};

/* 设备状态 */
#define HDF_DEV_UNUSED   0
#define HDF_DEV_BOUND    1
#define HDF_DEV_READY    2

/* ============================ 逻辑 Host（V0.4 W3）============================
 *
 * 借 OpenHarmony HDF 的「主从式」只借聚合这一层：一类控制器一个 host，
 * host 内的设备按 init_level 依次 probe。不搬的三件（D-V4-2）：
 *   DevHost 用户态进程 / IPC / IO Dispatcher 序列化 —— MCU 上没有用户态，
 *   加这两样换来的是启动时间和 RAM 开销，不是能力。
 *
 * 仍是纯静态表 + 零 malloc（H2）：host 表是编译期常量，注册只写指针。
 */
typedef struct hdf_host_desc {
    const char              *name;              /* "host.gpio"，诊断用 */
    const char              *controller_class;  /* HDF_IFACE_GPIO 等；NULL = 混合/未知 */
    const hdf_device_desc_t *devices;           /* 本 host 的设备描述数组 */
    uint32_t                 device_count;
    uint8_t                  policy;            /* HDF_POLICY_* */
} hdf_host_t;

/* 服务发布策略（2 值精简，不搬 OH 的 0/1/2 三态）：
 *   NONE   —— 本 host 下的设备**不登记为可发现服务**：find_first(服务类型) 看不到它们；
 *             按路径/角色仍能取到（那是"明确知道自己在用什么"的场景）。
 *   PUBLIC —— 参与服务发现，find_first 可见。 */
#define HDF_POLICY_NONE     0u
#define HDF_POLICY_PUBLIC   1u

int hdf_host_register(const hdf_host_t *host);

uint32_t          hdf_host_count(void);
const hdf_host_t *hdf_host_at(uint32_t idx);

/* 设备所属 host 的名字；未归属任何 host 时返回 "host.default" */
const char *hdf_device_host_name(hdf_device_t dev);

/* 该设备的服务是否对外发布（受所属 host 的 policy 决定） */
uint8_t hdf_device_published(hdf_device_t dev);

/* ============================ 驱动入口 ============================ */

typedef struct hdf_driver_entry {
    const char *name;                       /* 与 desc->driver 匹配 */
    int  (*bind)(hdf_device_t dev);         /* 解析配置、申请对象；不做 IO */
    int  (*init)(hdf_device_t dev);         /* 初始化硬件；可阻塞 */
    void (*release)(hdf_device_t dev);
} hdf_driver_entry_t;

/* 静态注册（ELF 段收集）。ARM 侧可用；host/单测请用 hdf_driver_register */
#define HDF_DRIVER_REGISTER(var, entry)                                  \
    __attribute__((section(".hdf_drivers"), used))                       \
    static const hdf_driver_entry_t _hdf_drv_##var = (entry)

/* 运行期注册：把驱动入口登记进表。返回 HDF_E_NOMEM 表示表满 */
int hdf_driver_register(const hdf_driver_entry_t *entry);

/* 运行期注册设备描述。返回 HDF_E_NOMEM 表示表满 */
int hdf_device_register(const hdf_device_desc_t *desc);

/* 清空注册表（仅单测用；生产代码不得调用） */
void hdf_registry_reset(void);

/* 已注册驱动数量（诊断用）。
 * 设备数量 hdf_device_count() 已迁到 hdi/include/hdf_system_if.h —— 那是装配期契约。 */
uint32_t hdf_driver_count(void);

/* ============================ 生命周期 ============================ */

/* 设备管理器初始化：init_level 在外层、host 在内层依次 probe。
 * 档位放外层使跨 host 的依赖自动成立，不再依赖 host 注册顺序。 */
int  hdf_devmgr_init(void);

/* hdf_init() / hdf_deinit() 已迁到 hdi/include/hdf_system_if.h。
 * 本文件的 hdf_devmgr_init() 是框架内部入口（按 init_level 分档 probe），
 * 对外请用 hdf_init() —— 两者的差别在 V0.4 就定了，别混用。 */

/* 单独 probe 一个描述（不经过 host 表）。归属 host 按**描述指针**反查：
   传进来的是副本（例如自己拷贝了一份 desc 结构体）时查不到，落到 host.default。
   这是 V0.4 起就有的语义，保留是因为单测大量"临时描述直接 probe"依赖它；
   要按 host 表里的 policy 生效，走 hdf_devmgr_init() 或内部 probe_in_host()。 */
int  hdf_device_probe(const hdf_device_desc_t *desc);

/* ============================ 设备查找 ============================ */

/* 按路径精确查找，返回句柄并 +1 引用；用完必须 hdf_device_put */
hdf_device_t hdf_device_get(const char *path);

/* hdf_device_get_role() 已迁到 hdi/include/hdf_system_if.h —— 上层按角色取设备的入口。 */

/* 按服务类型找第一个，如 "sensor"。
 * V0.4 W3 起只返回**已发布**的设备：所在 host 的 policy = HDF_POLICY_NONE 时，
 * 该设备按角色/路径可取，但不参与服务发现。 */
hdf_device_t hdf_device_find_first(const char *service_type);

/* 设备句柄操作（put / ops / service_check / caps）已迁到 hdi/include/hdf_types.h ——
 * 那是"拿到句柄之后怎么用"，与"怎么拿到句柄"（hdf_system_if.h）不是一回事。 */

/* ============================ 中断统一 ============================ */

#define HDF_IRQ_TRIG_RISING    0
#define HDF_IRQ_TRIG_FALLING   1
#define HDF_IRQ_TRIG_BOTH      2
#define HDF_IRQ_TRIG_HIGH      3
#define HDF_IRQ_TRIG_LOW       4

/*
 * 中断处理函数在中断上下文执行（H5）：
 *  - 禁止任何可能阻塞的调用
 *  - 处理时间应 < 10 us；耗时逻辑用工作队列转移
 */
typedef void (*hdf_irq_handler_t)(uint16_t irq, void *arg);

int  hdf_irq_register(uint16_t irq, uint8_t trigger, hdf_irq_handler_t h, void *arg);
int  hdf_irq_unregister(uint16_t irq);
int  hdf_irq_enable(uint16_t irq);
int  hdf_irq_disable(uint16_t irq);
void hdf_irq_clear(uint16_t irq);

/* 派发入口：ARM 上由向量表/port 调用；host 上可手动调用验证派发与使能语义 */
int      hdf_irq_dispatch(uint16_t irq);
uint32_t hdf_irq_count(void);
void     hdf_irq_reset(void);          /* 仅单测用 */

/* ============================ 延时 ============================ */

/*
 * 规则（违反会出偶发时序错，且极难查）：
 *   < 1 ms  → hdf_udelay（忙等，基于架构周期计数器；禁止 > 1000 us）
 *   >= 1 ms → hdf_mdelay（内部走 drv_sleep_us，允许调度）
 */
void hdf_udelay(uint32_t us);        /* 忙等，精度 ±5%，us 必须 <= 1000 */
void hdf_mdelay(uint32_t ms);        /* 允许调度 */

#ifdef __cplusplus
}
#endif

#endif /* DRIVER_FRAMEWORK_H */
