/*
 * err.c —— 错误码到字符串（kernel/utils）
 *
 * 从旧 osal/common/osal_assert.c 拆出来的三块之一（V0.5 §4.5 迁移映射）：
 *   错误码/版本 → kernel/utils/    panic 出口 → kernel/support/security/
 * 拆的理由：错误码与版本是**全层级通用的支撑**，不属于任何 RTOS 的实现，
 * 也就不该藏在某个 OS 的 port 旁边。
 */

#include "kal.h"

const char *osal_err_str(int err)
{
    switch (err) {
    case OSAL_OK:          return "OSAL_OK";
    case OSAL_E_INVAL:     return "OSAL_E_INVAL";
    case OSAL_E_TIMEOUT:   return "OSAL_E_TIMEOUT";
    case OSAL_E_NOMEM:     return "OSAL_E_NOMEM";
    case OSAL_E_BUSY:      return "OSAL_E_BUSY";
    case OSAL_E_NOSYS:     return "OSAL_E_NOSYS";
    case OSAL_E_IO:        return "OSAL_E_IO";
    case OSAL_E_STATE:     return "OSAL_E_STATE";
    case OSAL_E_PERM:      return "OSAL_E_PERM";
    default:               return "OSAL_E_UNKNOWN";
    }
}
