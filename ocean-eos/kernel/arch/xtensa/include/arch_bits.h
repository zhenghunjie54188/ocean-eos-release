/*
 * arch_bits.h —— Xtensa 指令架构适配：前导/末尾零计数
 *
 * 语义与其它 ISA 一致：0 输入统一返回 32（便于上层判"空"）。
 * 用 GCC __builtin_clz/ctz（Xtensa 有 NSA/NSAU 时编译成单指令，否则走 libgcc）。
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
