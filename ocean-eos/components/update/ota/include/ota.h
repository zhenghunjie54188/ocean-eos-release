/**
 * @file ota.h
 * @brief 组件 ota（A/B 双槽 + 试运行 + 回滚）
 * @ingroup group_comp_ota
 */

/*
 * ota.h —— 组件 ota（A/B 双槽 + 试运行 + 回滚）
 *
 * 为什么 ota 不直接 include fs.h / net.h：
 *   分层规则 R2 禁止组件互 include。真实依赖方向是"上层把包源接进来"：
 *     ota_source_fn 提供"读下一块镜像"
 *   由 app 或测试把 fs 的读函数包装成这个回调。好处是：
 *     - ota 可以被单测用"内存数组"驱动，不需要真文件系统
 *     - 换传输方式（串口/HTTP/本地文件）不改 ota 一行
 *
 * A/B 与回滚的状态机（本组件唯一值得单独说的设计）：
 *   begin/write/finish   把镜像写进"非活动槽"，槽头状态 = PENDING
 *   boot                 发现 PENDING → 返回 TRIAL（试运行），试运行次数 +1
 *   试运行成功 → confirm  槽状态 = CONFIRMED，清除 pending
 *   试运行失败（重启）    下次 boot 看到 attempts >= 1 → 把该槽作废，返回 ROLLBACK
 *
 * 于是"新固件起不来"这件事不需要看门狗参与：只要开机流程在自检失败时
 * 不调 confirm，重启一次就自动回到旧固件。看门狗只负责让机器重启。
 *
 * 清单（报告 §6 W4 验收）：
 *   升级成功 1 例 → 版本变化 + 读回镜像逐字节一致
 *   回滚 1 例     → 未确认情况下二次启动回到旧版本
 */

#ifndef OTA_H
#define OTA_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTA_OK          0
#define OTA_E_ARG     (-1)
#define OTA_E_NODEV   (-2)   /* 找不到 storage 角色 */
#define OTA_E_NOSPACE (-3)   /* 镜像超过槽容量 */
#define OTA_E_IO      (-4)
#define OTA_E_CRC     (-5)   /* 镜像校验失败 */
#define OTA_E_STATE   (-6)   /* 调用顺序不对（未 begin 就 write 等） */
#define OTA_E_NOSLOT  (-7)   /* 两个槽都不可启动 */

/* boot 结果 */
#define OTA_BOOT_ACTIVE    0   /* 正常启动已确认的固件 */
#define OTA_BOOT_TRIAL     1   /* 试运行新固件：自检通过后必须 ota_confirm() */
#define OTA_BOOT_ROLLBACK  2   /* 已回滚到旧固件（上次试运行没确认） */

#define OTA_SLOT_A  0u
#define OTA_SLOT_B  1u

/* 分区偏移（与 host flash / stm32 flash 的分区表一致，见 host_flash_ll.c 顶部） */
#define OTA_SLOT_A_BASE  16384u
#define OTA_SLOT_B_BASE  32768u
#define OTA_SLOT_SIZE    16384u
#define OTA_META_BASE    49152u
#define OTA_SLOT_HDR     32u
#define OTA_MAX_IMAGE    (OTA_SLOT_SIZE - OTA_SLOT_HDR)

/* 包源回调：把镜像读进 buf，返回实际字节数（<0 表示错误） */
typedef int (*ota_source_fn)(void *ctx, uint32_t off, void *buf, size_t len);

/**
 * @brief  挂载：读两个槽头与元数据，确定活动槽
 * @return OTA_OK / OTA_E_NODEV / OTA_E_NOSLOT
 * @note   两槽都无效（全新设备）时返回 OTA_E_NOSLOT，但组件仍可用：
 *         此时 begin/finish 会把镜像写进槽 A，finish 之后才有可启动槽。
 */
int ota_init(void);

/**
 * @brief  开始一次升级
 * @param  version     新固件版本号（必须 > 当前活动版本，否则 OTA_E_STATE）
 * @param  image_size  镜像字节数（<= OTA_MAX_IMAGE）
 * @return OTA_OK / OTA_E_ARG / OTA_E_NOSPACE / OTA_E_STATE / OTA_E_IO
 * @note   会擦除目标槽；调用前后的掉电都不会破坏活动槽。
 */
int ota_begin(uint32_t version, uint32_t image_size);

/** @brief 顺序写入镜像；总长不得超过 begin 声明的 image_size */
int ota_write(const void *buf, size_t len);

/**
 * @brief  收尾：校验长度与 CRC，把槽头标为 PENDING，并登记"待试运行"
 * @return OTA_OK / OTA_E_STATE / OTA_E_CRC / OTA_E_IO
 */
int ota_finish(void);

/** @brief 试运行成功：PENDING → CONFIRMED，清除待试运行标记 */
int ota_confirm(void);

/**
 * @brief  启动判定（必须在 ota_init 之后调用一次）
 * @return OTA_BOOT_ACTIVE / OTA_BOOT_TRIAL / OTA_BOOT_ROLLBACK
 */
int ota_boot(void);

/** @brief 从包源整包升级（begin + 读源 + write + finish 的便捷封装） */
int ota_upgrade_from_source(ota_source_fn src, void *ctx, uint32_t version,
                            uint32_t image_size);

int      ota_active_slot(void);
uint32_t ota_version(void);
uint32_t ota_image_size(void);

/** @brief 读活动槽镜像（用于校验/差分升级）；off 越界返回 OTA_E_ARG */
int ota_read(void *buf, size_t len, uint32_t off);

/** @brief 仅单测：清内存状态，不碰 Flash */
void ota_reset(void);

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
#define OTA_SVC_IFACE "ota"
typedef struct {
    int  (*init)(void);
    int  (*boot)(void);
    int  (*active_slot)(void);
    void (*reset)(void);
} ota_svc_t;

#ifdef __cplusplus
}
#endif

#endif /* OTA_H */
