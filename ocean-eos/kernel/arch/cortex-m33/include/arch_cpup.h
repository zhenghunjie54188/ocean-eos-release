/*
 * arch_cpup.h —— Cortex-M33 指令架构适配（接口预留，未实现）
 *
 * 状态：stub（提案 §8 R8：只能写"接口预留，未实现"，不得写"已支持"）。
 * 与 M4 的差别：M33 有 TrustZone，周期计数的访问可能受 MPU/安全属性限制；
 * 真正落实现时要在安全侧与非安全侧各验一次，不能照抄 M4 的地址直接读。
 *
 * 需要 cpup 时：把 ext/cpup 的构建对象换成 cortex-m33，并在此实现
 * arch_cycle_enable / arch_cycle_count 两个内联函数。
 */

#ifndef ARCH_CPUP_H
#define ARCH_CPUP_H

#include <stdint.h>

#define ARCH_HAS_CYCLE_COUNTER 0   /* 0 = 本架构未提供周期计数 */

static inline void     arch_cycle_enable(void) { }
static inline uint32_t arch_cycle_count(void)  { return 0u; }

#endif /* ARCH_CPUP_H */
