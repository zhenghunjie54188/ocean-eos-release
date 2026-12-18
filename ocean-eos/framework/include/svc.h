/**
 * @file svc.h
 * @brief 服务对接层（框架对下的唯一入口）
 * @ingroup group_framework
 */

/*
 * svc.h —— 服务对接层（框架对下的唯一入口）
 *
 * 职责：SAMGR 查找 → iface_type 校验 → caps 校验 → 句柄缓存。
 * 上层（want / launcher / ctx）不直接调 samgr_*；将来换实现（跨核时换 IPC
 * proxy）只改 svc.c。
 *
 * 语义（13 §13.5 ⑤ / §9.3 E-1/E-2）：
 *   - 未注册 / 未就绪 → FND_E_NODEV
 *   - iface 不匹配     → FND_E_NOOPS
 *   - caps 不足        → FND_E_PERM
 *   - 缓存表满         → FND_E_NOMEM
 *   - need_caps 为 0 = 不校验；非 0 时必须是服务 desc.caps 的子集
 *     （服务方 caps 为 0 且 need_caps 非 0 → FND_E_PERM）
 *   - 缓存项记录 id / iface_type / caps / iface：命中时校验状态仍为
 *     READY/BUSY，并订阅 samgr 状态变化，状态一变即失效
 */

#ifndef FRAMEWORK_SVC_H
#define FRAMEWORK_SVC_H

#include <stddef.h>
#include <stdint.h>

#include "samgr.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SVC_MAX
#define SVC_MAX 8u
#endif

/** 按 ID 取服务接口（带缓存）。
 * @pre  id 非 0；iface 非 NULL；out 非 NULL
 * @post 成功写下接口指针并返回 FND_OK（命中缓存不重复查 SAMGR）；
 *       未注册/未就绪返回 FND_E_NODEV；iface 不匹配返回 FND_E_NOOPS；
 *       caps 不足返回 FND_E_PERM；缓存满返回 FND_E_NOMEM
 * @isr  禁止（首次可能触发懒启动）
 * 上下文：任务上下文 */
int svc_get(samgr_id_t id, const char *iface, uint32_t need_caps, const void **out);

/** 按名字取服务接口（等价于先按名找 ID 再走 svc_get）。
 * @pre  name/iface/out 非 NULL
 * @post 成功写下接口指针并返回 FND_OK；找不到返回 FND_E_NODEV；
 *       iface/caps 错误语义同 svc_get
 * @isr  禁止
 * 上下文：任务上下文 */
int svc_get_by_name(const char *name, const char *iface, uint32_t need_caps,
                    const void **out);

/** 归还缓存项。
 * @pre  id 非 0
 * @post 移除对应缓存项并返回 FND_OK；不在缓存返回 FND_E_NOOPS
 * @isr  禁止
 * 上下文：任务上下文 */
int svc_put(samgr_id_t id);

/** 当前缓存项数量（诊断）。
 * @pre  无
 * @post 返回已缓存条目数
 * @isr  允许（只读计数）
 * 上下文：任意 */
uint32_t svc_count(void);

/** 清空缓存并重置订阅标记（仅单测用；samgr_reset 之后须调用）。
 * @pre  无
 * @post 缓存为空，下次调用重新订阅状态变化
 * @isr  禁止
 * 上下文：任务上下文（单测） */
void svc_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_SVC_H */
