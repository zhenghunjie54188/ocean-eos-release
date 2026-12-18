/*
 * arch_cpup.h —— RISC-V 指令架构适配（接口预留，未实现）
 *
 * 状态：stub。RISC-V 的周期计数走 mcycle CSR（需 M 态可读），
 * 与 ARM 的 DWT 语义不同：mcycle 是 64 位且在部分实现上可被关掉。
 * 落实现时按 64 位读，避免 32 位截断带来的频繁回绕。
 */

#ifndef ARCH_CPUP_H
#define ARCH_CPUP_H

#include <stdint.h>

#define ARCH_HAS_CYCLE_COUNTER 0

static inline void     arch_cycle_enable(void) { }
static inline uint32_t arch_cycle_count(void)  { return 0u; }

#endif /* ARCH_CPUP_H */
