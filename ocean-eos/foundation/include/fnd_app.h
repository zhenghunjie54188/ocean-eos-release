/**
 * @file fnd_app.h
 * @brief 应用编程模型（V0.6 / W7，V0.8 接入 launcher）
 * @ingroup group_fnd_core
 */

/*
 * fnd_app.h —— 应用编程模型（V0.6 / W7，V0.8 接入 launcher）
 *
 * 定位：给应用一个统一的"描述符 + 生命周期 + 依赖注入"入口，取代应用直接
 * include fnd_devmgr.h / fnd_devio.h 拿设备（V6-9 / 门禁17）。
 *
 * 与 fnd_ability 的关系：fnd_ability 是"能力"（可复用的行为单元），本层是
 * "应用"（把这些能力组织成进程的那个东西）。
 *
 * V0.8 起编排那一半有了调用方：framework/src/launcher.c 用 start_one /
 * stop_one / destroy_one / state / info_at 做 priority 排序、DEGRADED 标记、
 * restart 与 stats；fnd_app_get 仍继续做角色解析。
 */

#ifndef FND_APP_H
#define FND_APP_H

#include <stddef.h>
#include <stdint.h>

#include "fnd_devio.h"          /* fnd_dev_t 与器件能力封装：应用唯一需要的能力面 */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fnd_app_ctx fnd_app_ctx_t;

typedef struct {
    int  (*on_create)(fnd_app_ctx_t *ctx);   /* 解析依赖、订阅事件；不阻塞 */
    int  (*on_start)(fnd_app_ctx_t *ctx);    /* 起定时器/任务 */
    void (*on_stop)(fnd_app_ctx_t *ctx);     /* 停定时器/任务 */
    void (*on_destroy)(fnd_app_ctx_t *ctx);  /* 归还角色句柄、退订 */
} fnd_app_ops_t;

typedef struct {
    const char          *name;       /* 唯一名，如 "app.led" */
    const fnd_app_ops_t *ops;
    const char *const    *requires;  /* 依赖的角色名，NULL 结尾；可为 NULL */
    uint32_t              stack_bytes; /* 若该应用需要独立任务栈 */
    uint8_t               priority;    /* 启动优先级，数值越大越先 start */
} fnd_app_desc_t;

/* App 状态（launcher 对外映射为 launcher_state_t）。
 *   IDLE → CREATED → STARTED / DEGRADED；失败 → FAILED；stop → STOPPED */
typedef enum {
    FND_APP_IDLE = 0,
    FND_APP_CREATED,
    FND_APP_STARTED,
    FND_APP_STOPPED,
    FND_APP_DEGRADED,       /* 已启动，但 requires 角色缺失（能力不全） */
    FND_APP_FAILED          /* on_create / on_start 返回非 0 */
} fnd_app_state_t;

/* 初始化顺序枚举用信息（launcher dump / stats 用）。 */
typedef struct {
    const char     *name;
    fnd_app_state_t state;
    uint8_t         priority;
    uint8_t         requires_total;
    uint8_t         requires_ok;
    int32_t         last_err;
} fnd_app_info_t;

/* App destroy 时的 ctx 释放钩子（framework ctx_ext 注册，用于自动退订）。 */
typedef void (*fnd_app_ctx_release_fn)(fnd_app_ctx_t *ctx);

/** 登记一个应用。
 * @pre  desc/desc->name/desc->ops 非 NULL
 * @post 成功占用槽位并置 IDLE；重名返回 FND_E_STATE；表满返回 FND_E_NOMEM
 * @isr  禁止
 * 上下文：任务上下文 */
int  fnd_app_register(const fnd_app_desc_t *desc);

/** 按优先级顺序 create + start 全部应用；任一失败不影响其余。
 * @pre  无
 * @post 返回首个失败回调的原始返回码（全部成功 FND_OK）；已启动的跳过
 * @isr  禁止
 * 上下文：任务上下文 */
int  fnd_app_start_all(void);

/** 启动单个应用（含 requires 角色检查；缺失时仍 create/start 但标 DEGRADED）。
 * @pre  name 非 NULL
 * @post 成功返回 FND_OK；找不到返回 FND_E_NOOPS；回调失败返回其返回码
 * @isr  禁止
 * 上下文：任务上下文 */
int  fnd_app_start_one(const char *name);

/** 停止单个应用（不销毁）。
 * @pre  name 非 NULL
 * @post 已启动则调 on_stop 并置 STOPPED；找不到返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int  fnd_app_stop_one(const char *name);

/** 销毁单个应用（已 create 则调 on_destroy 并触发 ctx 释放钩子）。
 * @pre  name 非 NULL
 * @post 回到 IDLE；找不到返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int  fnd_app_destroy_one(const char *name);

/** 停止全部应用（不销毁）。
 * @pre  无
 * @post 已启动的应用调 on_stop 并置 STOPPED
 * @isr  禁止
 * 上下文：任务上下文 */
void fnd_app_stop_all(void);

/** 销毁全部应用。
 * @pre  无
 * @post 已创建的应用调 on_destroy 并触发 ctx 释放钩子
 * @isr  禁止
 * 上下文：任务上下文 */
void fnd_app_destroy_all(void);

/** 应用内按角色取设备句柄；找不到返回 NULL（依赖方可降级）。
 * @pre  role 非 NULL
 * @post 成功返回句柄（+1 引用，用完 fnd_app_put）；失败返回 NULL
 * @isr  禁止
 * 上下文：任务上下文 */
fnd_dev_t fnd_app_get(fnd_app_ctx_t *ctx, const char *role);

/** 归还 fnd_app_get 取得的句柄。
 * @pre  dev 来自 fnd_app_get
 * @post 引用 -1；成功 FND_OK，参数非法 FND_E_INVAL
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_put(fnd_app_ctx_t *ctx, fnd_dev_t dev);

/** 查询单个 App 状态。
 * @pre  name/out 非 NULL
 * @post 成功写入状态并返回 FND_OK；找不到返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_state(const char *name, fnd_app_state_t *out);

/** 按登记顺序枚举第 idx 个 App 的信息（诊断/编排用）。
 * @pre  out 非 NULL
 * @post 成功写入并返回 FND_OK；idx 越界返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_app_info_at(uint32_t idx, fnd_app_info_t *out);

/** 注册 ctx 释放钩子（单槽，后注册覆盖；framework ctx_ext 用）。
 * @pre  fn 可为 NULL（解除）
 * @post 每次 App destroy 时以对应 ctx 调用
 * @isr  禁止
 * 上下文：任务上下文 */
void fnd_app_set_ctx_release_hook(fnd_app_ctx_release_fn fn);

/** 已登记数量（诊断/测试用）。
 * @pre  无
 * @post 返回已登记 App 数
 * @isr  禁止
 * 上下文：任务上下文 */
uint32_t fnd_app_count(void);

/** 清空登记表。
 * @pre  无
 * @post 登记表清空（仅单测用）
 * @isr  禁止
 * 上下文：任务上下文（单测） */
void fnd_app_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_APP_H */
