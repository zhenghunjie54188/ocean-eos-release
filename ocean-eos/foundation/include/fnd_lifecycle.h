/**
 * @file fnd_lifecycle.h
 * @brief 分层初始化（04 §4.2.4）
 * @ingroup group_fnd_core
 */

/*
 * fnd_lifecycle.h —— 分层初始化（04 §4.2.4）
 *
 * 失败策略（V0.8 / D-3 口径：只记录，不降级）：
 *   FND_INIT_SERVICE 及更早失败 → 记为首个致命失败码并由 run_all 返回，
 *                                由调用方决定处置（本版**不实现安全模式**，
 *                                不承诺"只跑日志与看门狗"）；
 *   FND_INIT_COMPONENT 及之后失败 → 记录并继续，由组件自行降级。
 *
 * 说明：旧注释写"进安全模式（只跑日志与看门狗）"，但代码从未实现该降级路径。
 * V0.8 选择改口径而非新增降级机制（立项书 §14 第 4 条），避免"注释承诺无实现"。
 */

#ifndef FND_LIFECYCLE_H
#define FND_LIFECYCLE_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FND_INIT_EARLY      0   /* 时钟、日志 */
#define FND_INIT_SERVICE    1   /* 服务总线、事件总线、设备管理器 */
#define FND_INIT_DEVICE     2   /* 调 hdf_init 挂载设备 */
#define FND_INIT_COMPONENT  3   /* 各组件 init */
#define FND_INIT_ABILITY    4   /* 应用 Ability */
#define FND_INIT_READY      5   /* 系统就绪，可对外服务 */
#define FND_INIT_MAX        5

typedef int (*fnd_init_fn)(void);

/** @brief 登记一个初始化钩子；同一 level 内按注册顺序执行 */
int fnd_lifecycle_register(uint8_t level, fnd_init_fn fn, const char *name);

/** @brief 按 level 从 0 到 FND_INIT_MAX 依次执行；返回第一个"致命"失败码 */
int fnd_lifecycle_run_all(void);

/** @brief 已登记的钩子数与最近一次执行的 level（诊断用） */
uint32_t fnd_lifecycle_count(void);
int32_t  fnd_lifecycle_last_level(void);

/** @brief 清空（仅单测用） */
void fnd_lifecycle_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_LIFECYCLE_H */
