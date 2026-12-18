/**
 * @file kal_error.h
 * @brief KAL 错误码（段 -1 .. -99）
 * @ingroup group_osal
 */

/*
 * kal_error.h —— KAL 错误码（段 -1 .. -99）
 *
 * 分段规则见 docs/output/standards/01-编码规范.md §2：
 *   -1 ..  -99  KAL（内核抽象层）
 *   -100 .. -199 driver（驱动子系统）
 *   -200 .. -299 Foundation
 * 现场只拿到一个负值，即可反推是哪一层出的问题。
 *
 * V0.5：本文件由 osal_err.h 改名而来。符号名保持 osal_*（见 D-V5-24）：
 *   接口收在 kal/include/，实现散在 rtos/<os>/kal/，符号不改名 —— 改名只带来
 *   20 多处链接风险，不带来任何能力。osal_err.h 保留为兼容别名。
 */

#ifndef KAL_ERROR_H
#define KAL_ERROR_H

#ifdef __cplusplus
extern "C" {
#endif

#define OSAL_OK          0
#define OSAL_E_INVAL    (-1)   /* 参数非法 / 句柄为空 */
#define OSAL_E_TIMEOUT  (-2)   /* 超时未满足 */
#define OSAL_E_NOMEM    (-3)   /* 内存池耗尽 */
#define OSAL_E_BUSY     (-4)   /* 队列满 / 资源被占用 */
#define OSAL_E_NOSYS    (-5)   /* 本 port 不支持该能力 */
#define OSAL_E_IO       (-6)   /* 底层 IO 错误 */
#define OSAL_E_STATE    (-7)   /* 状态错误（未初始化、上下文不允许） */
#define OSAL_E_PERM     (-8)   /* 权限 / 上下文禁止（如 ISR 中调阻塞接口） */

/**
 * @brief      错误码转可读字符串
 * @param[in]  err  OSAL_E_* 之一
 * @return     静态字符串，未知错误码返回 "OSAL_E_UNKNOWN"
 * @pre        err 可为任意 int（含未知码，不崩）
 * @post       返回静态字符串（常量池，不分配、不拷贝、调用方不得 free）
 * @isr        允许（无内部分配）
 * @since      v0.1.0
 * @ingroup    group_osal
 */
const char *osal_err_str(int err);

#ifdef __cplusplus
}
#endif

#endif /* KAL_ERROR_H */
