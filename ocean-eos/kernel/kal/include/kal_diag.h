/**
 * @file kal_diag.h
 * @brief KAL 诊断契约（与 RTOS 无关）
 * @ingroup group_osal
 */

/*
 * kal_diag.h —— KAL 诊断契约（与 RTOS 无关）
 *
 * 为什么诊断也归 KAL：
 *   panic、backtrace、错误码字符串这些能力，换 RTOS 时**不需要重写** ——
 *   它们只依赖 arch 层（读 PC/LR/栈指针）与 kernel/components，与调度器无关。
 *   但系统服务层需要它们，而系统服务层只允许依赖 KAL 与 HDI。
 *   把它们留在 kernel/components 而不进 KAL，唯一的结果就是上层越层 include ——
 *   V0.6 实测：foundation/src/bringup.c 直接引了 kernel/components/backtrace.h，
 *   就为了打一行 `[bt] depth=4` 的启动自检。
 *
 * 实现位置：kernel/components/backtrace/（不按 RTOS 分份，因为与 RTOS 无关）
 * 契约校验：check_kal_abi.py 把它们列入 PROVIDED_ELSEWHERE ——
 *   "不属于任何 RTOS 实现"是设计，不是缺失。
 */

#ifndef KAL_DIAG_H
#define KAL_DIAG_H

#include <stdint.h>
#include <stddef.h>   /* 注释里提到 NULL，检查器按字面扫 */

#ifdef __cplusplus
extern "C" {
#endif

/* 抓取当前调用链的返回地址。
 * @pre  frames 非空（max=0 时允许 NULL）；max 为期望最大层数
 * @post 返回实际写入层数（0..max），帧内容为返回地址
 * @isr  允许 —— 只读栈与帧指针，不分配内存、不加锁、不调用 OS */
uint32_t osal_backtrace_capture(uint32_t *frames, uint32_t max);

/* 在给定栈区间内扫"像返回地址"的值（帧指针链断裂时的兜底）。
 * @pre  frames 非空；stack_lo < stack_hi；区间必须落在已知栈范围内
 * @post 返回扫到的层数（0..max）
 * @isr  允许 —— 同上 */
uint32_t osal_backtrace_scan(uint32_t *frames, uint32_t max,
                             const uint32_t *stack_lo, const uint32_t *stack_hi);

#ifdef __cplusplus
}
#endif

#endif /* KAL_DIAG_H */
