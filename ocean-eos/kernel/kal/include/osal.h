/**
 * @file osal.h
 * @brief 兼容别名（V0.5 起）
 * @ingroup group_osal
 */

/*
 * osal.h —— 兼容别名（V0.5 起）
 *
 * 真正的契约已拆到 kal_*.h（5 个能力域）。保留本文件是为了让 30 多个既有
 * 文件不必改 `#include "osal.h"` 字面量 —— 目录重排不该制造一次无收益的大 diff
 * （提案 §8 R1）。新代码请直接 include "kal.h"。
 */

#ifndef OSAL_H
#define OSAL_H

#include "kal.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __cplusplus
}
#endif

#endif /* OSAL_H */
