/*
 * panic.c —— 统一崩溃出口的默认实现（kernel/support/security）
 *
 * 从旧 osal_assert.c 拆出（V0.5 §4.5）：panic 出口属**支撑模块**，
 * 因为它要管"断言策略、关中断、存现场、喂狗"这些安全相关的事，
 * 与 RTOS 端口无关。
 *
 * 分成三层，任一层可被覆盖：
 *   1. 本文件（weak）—— 打印位置与表达式，然后 abort()
 *   2. ext/diag        —— 若链接进来，eos_diag_on_panic() 先记一条故障现场
 *   3. 板级/产品       —— 定义同名 strong osal_panic() 覆盖整个出口
 *
 * 为什么默认是 weak：覆盖不需要改本文件，也就不需要在每个产品分支里维护一份拷贝。
 */

#include <stdio.h>
#include <stdlib.h>

#include "kal.h"
#include "arch_irq.h"      /* 崩溃路径不能依赖 KAL：调度器可能已经坏了 */
#include "security.h"

#if defined(__GNUC__) || defined(__clang__)
#define EOS_WEAK __attribute__((weak))
#else
#define EOS_WEAK
#endif

/* ext/diag 提供的现场留存钩子；未链接 diag 时符号不存在，弱引用使其为 NULL。 */
EOS_WEAK void eos_diag_on_panic(const char *file, int line, const char *expr);

EOS_WEAK const eos_assert_policy_t *eos_assert_policy(void)
{
    static const eos_assert_policy_t dflt = { 1u /* halt */, 1u /* print */ };
    return &dflt;
}

EOS_WEAK void osal_panic(const char *file, int line, const char *expr, const char *msg)
{
    /* 先关中断再记现场：否则在高优先级中断里再次触发断言时，
       两条 panic 的输出会互相插进对方中间，现场就废了。
       这里刻意用 arch_irq_disable 而不是 osal_crit_enter ——
       KAL 本身可能就是出事的原因，崩溃路径不能再依赖它。 */
    arch_irq_disable();

    if (eos_diag_on_panic != NULL) {
        eos_diag_on_panic(file, line, expr);
    }

    if (eos_assert_policy()->print != 0u) {
        fputs("\n[osal_panic] ", stderr);
        fputs((file != NULL) ? file : "?", stderr);
        fputc(':', stderr);
        fprintf(stderr, "%d", line);
        fputs(": assertion failed: ", stderr);
        fputs((expr != NULL) ? expr : "?", stderr);
        if (msg != NULL) {
            fputs("  (", stderr);
            fputs(msg, stderr);
            fputc(')', stderr);
        }
        fputc('\n', stderr);
        fflush(stderr);
    }

    /* halt 策略：native 走 abort()（SIGABRT → ctest 失败、ASan 出栈）；
       newlib 上也走 abort()（进死循环），配合调试器可停在故障点。 */
    abort();
}
