/**
 * @file launcher.h
 * @brief 启动编排（按 priority 拉起 / 失败隔离 / DEGRADED / restart）
 * @ingroup group_framework
 */

/*
 * launcher.h —— 启动编排（按 priority 拉起 / 失败隔离 / DEGRADED / restart）
 *
 * 与 fnd_app_start_all 的区别：launcher 在其语义之上补了状态可见
 * （DEGRADED 标记 + stats + dump + restart），并把失败变成可查的数字。
 */

#ifndef FRAMEWORK_LAUNCHER_H
#define FRAMEWORK_LAUNCHER_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LAUNCHER_STOPPED = 0,   /* 未启动 / 已停止 */
    LAUNCHER_RUNNING,       /* 已启动且依赖角色齐全 */
    LAUNCHER_DEGRADED,      /* 已启动，但 requires 角色缺失 */
    LAUNCHER_FAILED         /* on_create / on_start 失败 */
} launcher_state_t;

typedef struct {
    uint32_t total;      /* 已登记 App 总数 */
    uint32_t launched;   /* 已拉起（RUNNING + DEGRADED） */
    uint32_t failed;     /* 拉起失败（FAILED） */
    uint32_t degraded;   /* 其中降级（DEGRADED） */
} launcher_stats_t;

/** 拉起全部已注册 App：按 priority 降序 create + start。
 * @pre  已通过 fnd_app_register 登记 App
 * @post 单个失败不影响其余；requires 角色缺失标 DEGRADED；
 *       打印一行 [app] 启动 n/m 失败 k 降级 d
 * @return FND_OK（至少一个成功）/ FND_E_NOMEM（无 App）/ FND_E_STATE（全部失败）
 * @isr  禁止
 * 上下文：任务上下文 */
int launcher_start_all(void);

/** 停止全部 App（按启动顺序的逆序），不销毁。
 * @pre  无
 * @post 已启动的 App 调 on_stop 并回到 STOPPED
 * @isr  禁止
 * 上下文：任务上下文 */
void launcher_stop_all(void);

/** 重启单个 App（故障恢复 / 配置变更用）：stop → destroy → create → start。
 * @pre  app_name 非 NULL 且已登记
 * @post 成功回到 RUNNING / DEGRADED；未登记返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int launcher_restart(const char *app_name);

/** 查询单个 App 状态。
 * @pre  app_name/out 非 NULL
 * @post 写入状态并返回 FND_OK；未登记返回 FND_E_NOOPS；参数空返回 FND_E_INVAL
 * @isr  禁止
 * 上下文：任务上下文 */
int launcher_app_state(const char *app_name, launcher_state_t *out);

/** 统计：总数 / 已拉起 / 失败 / 降级。
 * @pre  out 非 NULL（为 NULL 时静默返回）
 * @post 写入统计
 * @isr  禁止
 * 上下文：任务上下文 */
void launcher_stats(launcher_stats_t *out);

/** 诊断 dump（文本：首行 `boot_ms=<ms> apps=<n>`，随后一行一个 App：name STATE requires=x/y）。
 * @pre  buf 非 NULL 且 cap > 0
 * @post 写入以 0 结尾的多行文本并返回字节数（不含 0）；cap 不足返回 0 不写半截
 * @isr  禁止
 * 上下文：任务上下文 */
int launcher_dump(char *buf, size_t cap);

/** 状态枚举转字符串（dump 与日志共用）。
 * @pre  无
 * @post 返回静态字符串，未知值返回 "?"
 * @isr  允许（只读常量）
 * 上下文：任意 */
const char *launcher_state_name(launcher_state_t st);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_LAUNCHER_H */
