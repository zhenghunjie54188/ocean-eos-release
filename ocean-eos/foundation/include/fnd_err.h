/**
 * @file fnd_err.h
 * @brief Foundation 层错误码（段 -200 .. -299）
 * @ingroup group_fnd_core
 */

/*
 * fnd_err.h —— Foundation 层错误码（段 -200 .. -299）
 *
 * 分段规则见 docs/output/standards/01-编码规范.md §2。
 */

#ifndef FND_ERR_H
#define FND_ERR_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FND_OK          0
#define FND_E_INVAL    (-200)   /* 参数非法 */
#define FND_E_NODEV    (-201)   /* 设备角色不存在 / 服务未就绪 */
#define FND_E_NOOPS    (-202)   /* 服务 / 接口不存在或类型不符 */
#define FND_E_TIMEOUT  (-203)   /* 等待服务超时 */
#define FND_E_NOMEM    (-204)   /* 表满 / 池满 */
#define FND_E_BUSY     (-205)   /* 队列满 */
#define FND_E_STATE    (-206)   /* 状态不允许该操作 */
#define FND_E_UNSUP    (-207)   /* 本平台不支持 */
#define FND_E_FULL     (-208)   /* 容量上限 */
#define FND_E_PERM     (-209)   /* 能力位不足（V0.8：svc caps 校验） */

#ifdef __cplusplus
}
#endif

#endif /* FND_ERR_H */
