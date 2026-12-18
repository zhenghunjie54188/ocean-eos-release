/**
 * @file fnd_ability.h
 * @brief Ability 运行时（06）
 * @ingroup group_fnd_core
 */

/*
 * fnd_ability.h —— Ability 运行时（06）
 *
 * 四条必须遵守的规则（框架负责检查 A1/A2/A4，A3 由测试兜住）：
 *   A1 on_create 不得阻塞超过 10 ms
 *   A2 on_start 之后才允许发布事件
 *   A3 on_stop 之后必须能重新 on_start（故障自恢复的基础）
 *   A4 on_destroy 之后不得再有任何回调（框架注销其事件订阅）
 *
 * 状态机（V0.3 增 FAILED）：
 *   IDLE → CREATED → RUNNING → STOPPED → CREATED（可反复）
 *                        ↘ FAILED（on_start 非 0，错误码留存）
 *                        ↘ DESTROYED（不可复活）
 *   FAILED 不会被自动重启：先 stop() 落到 STOPPED，再由应用决定重试。
 *   理由：自动重启在"资源没就绪"这类原因下只会变成重启风暴。
 */

#ifndef FND_ABILITY_H
#define FND_ABILITY_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FND_ABILITY_MAX 8

typedef enum {
    FND_AB_IDLE = 0,      /* 已注册未创建 */
    FND_AB_CREATED,       /* on_create 完成 */
    FND_AB_RUNNING,       /* on_start 完成 */
    FND_AB_STOPPED,
    FND_AB_DESTROYED,
    FND_AB_FAILED         /* on_create / on_start 返回非 0（V0.3 W1：失败必须可见） */
} fnd_ab_state_t;

typedef struct {
    const char *name;                    /* 唯一名，如 "ability.led" */
    int  (*on_create)(void);             /* 申请资源、订阅事件；不得阻塞 */
    int  (*on_start)(void);              /* 开始工作 */
    void (*on_stop)(void);               /* 停止工作；释放运行时资源 */
    void (*on_destroy)(void);            /* 彻底释放 */
} fnd_ability_t;

/** 注册 Ability。
 * @pre  ab/ab->name 非 NULL；on_create/on_start 非 NULL
 * @post 成功占用槽位并置 IDLE；重名返回 FND_E_STATE；表满返回 FND_E_FULL
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_ability_register(const fnd_ability_t *ab);

/** 依次 create + start 所有已注册 Ability。
 * @pre  无
 * @post 每个 Ability 独立推进；返回首个失败码（全部成功为 FND_OK）
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_ability_start_all(void);

/** 按名字启动单个 Ability（A3 的验证入口）。
 * @pre  name 非 NULL
 * @post 成功置 RUNNING；找不到返回 FND_E_NOOPS；状态不允许返回 FND_E_STATE
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_ability_start(const char *name);

/** 按名字停止单个 Ability。
 * @pre  name 非 NULL
 * @post RUNNING/FAILED 均可落到 STOPPED（FAILED 需先 stop 才能重试）
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_ability_stop(const char *name);

/** 停止并销毁全部。
 * @pre  无
 * @post 所有 Ability 进入 DESTROYED（不可复活）
 * @isr  禁止
 * 上下文：任务上下文 */
void fnd_ability_destroy_all(void);

/** 查询状态。
 * @pre  out 非 NULL；name 非 NULL
 * @post 成功写入状态并返回 FND_OK；找不到返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int fnd_ability_state(const char *name, fnd_ab_state_t *out);

/**
 * @brief  取最近一次失败的回调返回值（on_create / on_start 的原始 rc）
 * @param  name 目标 Ability 名；找不到返回 FND_E_NOOPS
 * @param  out  失败时写入；成功启动过的 Ability 为 0
 * @return 0 成功；FND_E_NOOPS 找不到该 Ability
 * @pre   out 非 NULL
 * @post  成功写入最后错误码
 * @isr   禁止
 * @note   FAILED 与"还没启动"的区别只有这里能看出来：
 *         状态说"没跑起来"，错误码说"为什么"。
 */
int fnd_ability_last_err(const char *name, int32_t *out);

/**
 * @brief  把所有 Ability 的 名字/状态/错误码 写成多行文本（诊断用）
 * @param  buf 输出缓冲
 * @param  cap buf 的容量（字节）
 * @return 写入字节数（不含结尾 0）；cap 不足返回 0 且不写半截
 * @pre    buf 非 NULL 且 cap > 0
 * @post   写入 `name STATE err=N\n` 行文本（成功时）
 * @isr    禁止
 * @note   一行一个：`name RUNNING err=0`。
 */
uint32_t fnd_ability_dump(char *buf, size_t cap);

/** 状态枚举转字符串（dump 与日志共用，避免两处各写一份映射）。
 * @pre  无
 * @post 返回静态字符串，未知值返回 "?"
 * @isr  允许（只读常量）
 * 上下文：任意 */
const char *fnd_ability_state_name(fnd_ab_state_t st);

/** 已注册数量。
 * @pre  无
 * @post 返回已注册 Ability 数
 * @isr  允许（只读计数）
 * 上下文：任意 */
uint32_t fnd_ability_count(void);

/** 处于 RUNNING 的数量。
 * @pre  无
 * @post 返回 RUNNING 状态数量
 * @isr  禁止
 * 上下文：任务上下文 */
uint32_t fnd_ability_running(void);

/** 清空注册表。
 * @pre  无
 * @post 注册表清空（仅单测用）
 * @isr  禁止
 * 上下文：任务上下文（单测） */
void fnd_ability_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_ABILITY_H */
