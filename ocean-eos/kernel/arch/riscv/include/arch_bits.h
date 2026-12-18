/*
 * arch_bits.h —— RISC-V 指令架构适配：前导/末尾零计数
 *
 * clz/ctz 的 0 输入在硬件上无定义，统一约定返回 32。
 * 实现：GCC __builtin_clz/ctz（rv32 无原生 CLZ 时 GCC 会展开为软件序列）。
 */

#ifndef ARCH_BITS_H
#define ARCH_BITS_H

#include <stdint.h>

static inline uint32_t arch_clz(uint32_t v)
{
    return (v != 0u) ? (uint32_t)__builtin_clz(v) : 32u;
}

static inline uint32_t arch_ctz(uint32_t v)
{
    return (v != 0u) ? (uint32_t)__builtin_ctz(v) : 32u;
}

#endif /* ARCH_BITS_H */
