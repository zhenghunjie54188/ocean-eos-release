/**
 * @file kv.h
 * @brief 键值存储（双页 A/B + CRC）
 * @ingroup group_comp_kv
 */

/*
 * kv.h —— 键值存储（双页 A/B + CRC）
 *
 * 为什么是 A/B 双页而不是"原地更新"：
 *   NOR Flash 擦除期间掉电，那一页就废了。若只有一页，配置全丢。
 *   双页轮换保证任何时刻至少有一页是完整可读的——写入永远写到"另一页"，
 *   写成功之后才切换。这是 OTA 之外唯一需要断电安全的地方。
 *
 * 存储后端通过 HDF 角色取（默认 "storage.main"），因此本组件不认识任何 MCU。
 */

#ifndef KV_H
#define KV_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KV_OK          0
#define KV_E_ARG     (-1)
#define KV_E_NODEV   (-2)   /* 找不到 storage 角色 */
#define KV_E_NOSPACE (-3)   /* 条目数或尺寸超限 */
#define KV_E_IO      (-4)   /* 后端读写失败 */
#define KV_E_CRC     (-5)   /* 两页都不可用（全新设备或被破坏） */
#define KV_E_NOENT   (-6)   /* 键不存在 */

#ifndef KV_MAX_ENTRIES
#define KV_MAX_ENTRIES 16u
#endif
#ifndef KV_KEY_MAX
#define KV_KEY_MAX     16u
#endif
#ifndef KV_VAL_MAX
#define KV_VAL_MAX     32u
#endif

/** @brief 挂载：选有效页并载入内存表；两页都无效时按"空配置"启动并返回 KV_E_CRC */
int kv_init(void);

/** @brief 当前生效的页序号（诊断用；0/1 轮换） */
uint32_t kv_active_page(void);

/** @brief 当前代数（每次 commit +1） */
uint32_t kv_generation(void);

int kv_set_u32(const char *key, uint32_t v);
int kv_get_u32(const char *key, uint32_t *out);

int kv_set_str(const char *key, const char *v);
int kv_get_str(const char *key, char *buf, size_t len);

int kv_del(const char *key);

/**
 * @brief      把内存表落盘到"另一页"，成功后切换
 * @return     KV_OK / KV_E_IO / KV_E_NOSPACE
 * @note       写入顺序：擦除目标页 → 写数据 → 回读校验 → 切换。
 *             任一步失败都保持原页有效，**不会出现两页都坏的中间态**。
 */
int kv_commit(void);

/** @brief 清空（擦两页并清内存表），用于恢复出厂 */
int kv_erase_all(void);

/** @brief 内存表里的条目数 */
uint32_t kv_count(void);

/** @brief 仅单测用：清空内存状态，不碰 Flash */
void kv_reset(void);

/**
 * @brief      把 kv 挂成 fnd_config 的持久化后端（V0.1 T3）
 * @return     KV_OK / -1
 * @note       方向是 kv → config：组件依赖 Foundation，反过来不行（R2）。
 *             必须在 kv_init() 成功之后调用；之前调用也能注册，但读写会失败。
 *             注册后 fnd_config_set_*() 会自动落盘，get 未命中时会先回读。
 */
int kv_bind_config(void);

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
#define KV_SVC_IFACE "kv"
typedef struct {
    int      (*init)(void);
    int      (*set_u32)(const char *key, uint32_t v);
    int      (*get_u32)(const char *key, uint32_t *out);
    int      (*commit)(void);
    uint32_t (*count)(void);
    void     (*reset)(void);
} kv_svc_t;

#ifdef __cplusplus
}
#endif

#endif /* KV_H */
