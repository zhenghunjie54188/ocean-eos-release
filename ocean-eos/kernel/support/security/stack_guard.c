/*
 * stack_guard.c —— 栈底魔数校验（kernel/support/security）
 *
 * 用途：线程栈溢出是最难查的一类故障 —— 现象可能是"某个无关变量被改"，
 * 也可能直接跑飞。栈底魔数能在调度点便宜地发现它（4 B 写入 + 一次比较）。
 *
 * 两个刻意的取舍：
 *   1. 魔数用固定值而不是随机值：可复现性优先于防篡改，这是诊断不是安全边界
 *   2. check() 区分 "未 arm" 与 "完好"：把二者合成"0 = OK"会让"忘了 arm"
 *      看起来像"栈没问题"，那是最坏的假阴性
 */

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include "security.h"

#define EOS_STACK_MAGIC 0x5AA5C33Cu

int eos_stack_guard_arm(void *stack_mem, uint32_t stack_bytes)
{
    if (stack_mem == NULL || stack_bytes < sizeof(uint32_t)) return EOS_STACK_CLOBBERED;
    *(volatile uint32_t *)stack_mem = EOS_STACK_MAGIC;
    return EOS_STACK_OK;
}

int eos_stack_guard_check(const void *stack_mem, uint32_t stack_bytes)
{
    if (stack_mem == NULL || stack_bytes < sizeof(uint32_t)) return EOS_STACK_CLOBBERED;

    uint32_t v = *(const volatile uint32_t *)stack_mem;
    if (v == EOS_STACK_MAGIC) return EOS_STACK_OK;

    /* 全 0 视为未 arm：静态分配的栈在 .bss 里本来就是 0，
       这条规则让"没调用 arm"与"被踩成 0"可区分（后者极罕见，
       真出现时按未 arm 处理也只是少一次报警，不会误报）。 */
    if (v == 0u) return EOS_STACK_UNARMED;
    return EOS_STACK_CLOBBERED;
}
