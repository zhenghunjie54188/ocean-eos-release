/**
 * @file fnd_cap.h
 * @brief 能力查询（03 §3.6）
 * @ingroup group_fnd_core
 */

/*
 * fnd_cap.h —— 能力查询（03 §3.6）
 *
 * 为什么需要：同一份代码要跑在能力差异很大的后端上（native 无优先级、裸机无阻塞）。
 * 与其在运行时"跑到一半崩"，不如在初始化时问一句"你有没有这个能力"，没有就早失败。
 *
 * 用法：
 *     if (fnd_cap_require(FND_CAP_BLOCKING, "net 组件依赖阻塞语义") != FND_OK)
 *         return -1;      // 起不来就明确起不来，而不是偶发死锁
 */

#ifndef FND_CAP_H
#define FND_CAP_H

#include <stddef.h>
#include <stdint.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 与 OSAL 的能力位一一对应，但只暴露 Foundation 的使用视角 */
typedef enum {
    FND_CAP_PREEMPT  = 0,   /* 抢占式调度 */
    FND_CAP_PRIO     = 1,   /* 优先级真正生效（native 上不生效） */
    FND_CAP_BLOCKING = 2,   /* 阻塞语义有效（裸机上失效） */
    FND_CAP_ISR_API  = 3,   /* 支持 *_from_isr */
    FND_CAP_TIMER    = 4,
    FND_CAP_STAT     = 5
} fnd_cap_t;

/** @brief 查询单个能力 */
int fnd_cap_has(fnd_cap_t cap);

/**
 * @brief      要求某个能力，没有就返回 FND_E_UNSUP
 * @param[in]  cap   能力
 * @param[in]  why   失败时打印的原因（写清"谁需要它"，否则日志没用）
 *
 * @note       建议放在组件 init 的最前面：早失败优于运行中静默错误
 */
int fnd_cap_require(fnd_cap_t cap, const char *why);

/** @brief 原始能力位掩码（与 osal_caps() 同值），用于日志与诊断 */
uint32_t fnd_cap_mask(void);

/** @brief 能力名（日志用），未知返回 "?" */
const char *fnd_cap_name(fnd_cap_t cap);

/* ─────────── 资源存在性（不产生引用、不初始化）─────────── */

int fnd_cap_has_role(const char *role);                       /* 板上有这个设备角色 */
int fnd_cap_has_service(const char *name, const char *iface);  /* 服务已注册 */

#ifdef __cplusplus
}
#endif

#endif /* FND_CAP_H */
