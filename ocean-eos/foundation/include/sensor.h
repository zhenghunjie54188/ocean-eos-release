/**
 * @file sensor.h
 * @brief 传感器子系统（hardware 集 / SAMGR SA_ID_SENSOR，V0.8 做实）
 * @ingroup group_fnd_hw
 */

/*
 * sensor.h —— 传感器子系统（hardware 集 / SAMGR SA_ID_SENSOR，V0.8 做实）
 *
 * 职责：周期采样 → 缓存最近值 → 变化/阈值通知。不做融合、不做算法。
 * 通知出口：sensor_subscribe 回调 + 事件 FND_TOPIC_SENSOR_SAMPLE
 * （负载 sensor_event_t，含 name/value/reason）。
 *
 * 裁剪：随 hardware 集；裁掉后登记点与实现一起消失。
 */

#ifndef SENSOR_H
#define SENSOR_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SENSOR_MAX
#define SENSOR_MAX 8u
#endif
#define SENSOR_NAME_MAX 12u
#define SENSOR_EVT_DELTA (1u << 0)
#define SENSOR_EVT_HIGH  (1u << 1)
#define SENSOR_EVT_LOW   (1u << 2)

typedef void (*sensor_cb_t)(const char *name, float value, uint8_t reason, void *arg);

typedef struct {
    char    name[SENSOR_NAME_MAX];
    float   value;
    uint8_t reason;
} sensor_event_t;

/** 注册一个传感器（绑定设备角色；设备缺失返回 FND_E_NODEV，不拖垮启动）。
 * @pre  name/role 非 NULL；name 长度 < SENSOR_NAME_MAX；period_ms > 0 时
 *       runtime 集需要已启用，否则只支持手动 sensor_refresh
 * @post 成功占用槽位并可选启动周期采样；重名返回 FND_E_STATE；表满返回 FND_E_NOMEM
 * @isr  禁止
 * 上下文：任务上下文 */
int sensor_register(const char *name, const char *role, uint32_t period_ms,
                    float delta, float lo, float hi);

/** 立即同步刷新一次（等价于一次周期采样）。
 * @pre  name 非 NULL
 * @post 读到新值并更新缓存/触发通知返回 FND_OK；未注册 NODEV；设备读失败 STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int sensor_refresh(const char *name);

/** 读最近缓存值与数据年龄。
 * @pre  name/v 非 NULL；age_ms 可为 NULL
 * @post 成功写入值与年龄（ms）并返回 FND_OK；尚无样本返回 FND_E_STATE；未注册 NODEV
 * @isr  禁止
 * 上下文：任务上下文 */
int sensor_get(const char *name, float *v, uint32_t *age_ms);

/** 订阅某个传感器的变化/阈值通知（每传感器一个回调，后订阅覆盖）。
 * @pre  name/cb 非 NULL
 * @post 成功保存回调并返回 FND_OK；未注册返回 FND_E_NODEV
 * @isr  禁止
 * 上下文：任务上下文 */
int sensor_subscribe(const char *name, sensor_cb_t cb, void *arg);

/** 诊断 dump：一行一个传感器。
 * @pre  buf 非 NULL 且 cap > 0
 * @post 成功写入并返回字节数（不含 0）；cap 不足返回 0 不写半截
 * @isr  禁止
 * 上下文：任务上下文 */
uint32_t sensor_dump(char *buf, size_t cap);

/** 清空传感器表（仅单测用；停止并销毁定时器、归还设备引用）。
 * @pre  无
 * @post 传感器表为空
 * @isr  禁止
 * 上下文：任务上下文（单测） */
void sensor_reset(void);

/** 登记到 SAMGR（SA_ID_SENSOR / DEVICE 阶段）。
 * @pre  无
 * @post 已注册返回 FND_OK（重复调用返回 E_STATE）
 * @isr  禁止
 * 上下文：任务上下文 */
int sensor_register_svc(void);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_H */
