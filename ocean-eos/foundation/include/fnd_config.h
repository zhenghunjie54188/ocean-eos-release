/**
 * @file fnd_config.h
 * @brief 配置服务（04 §4.2.6）
 * @ingroup group_fnd_svc
 */

/*
 * fnd_config.h —— 配置服务（04 §4.2.6）
 *
 * 键名规范 域.项，如 net.ssid / ota.server_url。
 * 默认值集中在一张表里，便于审计：现场只改过哪几项，一目了然。
 *
 * MVP 用内存表；落盘通过持久化钩子由 components/kv 注入（V0.1 T3 起）。
 */

#ifndef FND_CONFIG_H
#define FND_CONFIG_H

#include <stdint.h>
#include "fnd_ext.h"   /* 持久化扩展点已迁出：kv 实现，config 调用 */
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* V0.9 三性：静态表容量编译期可覆盖（默认值 = V0.8 行为） */
#ifndef FND_CONFIG_MAX
#define FND_CONFIG_MAX 24
#endif
#ifndef FND_CONFIG_STR_MAX
#define FND_CONFIG_STR_MAX 48
#endif

/** @brief 注册默认值（同一 key 重复注册返回 FND_E_STATE） */
int fnd_config_default_u32(const char *key, uint32_t def);
int fnd_config_default_str(const char *key, const char *def);

/** @brief 读：key 不存在时写入并返回默认值 */
int fnd_config_get_u32(const char *key, uint32_t *out, uint32_t def);
int fnd_config_get_str(const char *key, char *buf, size_t len, const char *def);

/** @brief 写：返回 FND_OK / FND_E_NOMEM（表满） */
int fnd_config_set_u32(const char *key, uint32_t v);
int fnd_config_set_str(const char *key, const char *v);

/** @brief 已用 / 容量 */
uint32_t fnd_config_count(void);
uint32_t fnd_config_capacity(void);

/* ─────────────────── 持久化钩子（V0.1 T3 / P6 / P11）───────────────────
 *
 * 方向很重要：**由组件（kv）指进来**，Foundation 永远不 include 组件头。
 *   kv 侧：kv_bind_config() → fnd_config_set_persist(kv_get, kv_set)
 *   Foundation 侧：只认识两个函数指针
 * 反过来（config 调 kv）会让"底座"依赖"可裁剪件"——裁掉 kv 就编不过。
 *
 * 编码约定：u32 → "u:<十进制>"，str → "s:<原样>"。kv 是弱类型键值库，
 * 不带前缀就分不清 32 与 "32"。因此 kv 的单值上限（KV_VAL_MAX，默认 32 B）
 * 会把可持久化的字符串配置压到 29 B 以内——这是硬约束，见立项报告 §16 D-T5。
 *
 * 回调在**临界区之外**被调用：Flash 擦写是毫秒级，绝不能关中断去做。
 */


/** @brief 清空（仅单测用；不碰持久层） */
void fnd_config_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_CONFIG_H */
