/**
 * @file diag.h
 * @brief 诊断与异常处理（kernel/components/diag）
 * @ingroup group_kernel
 */

/*
 * diag.h —— 诊断与异常处理（kernel/components/diag）
 *
 * 组件三项里的第三项（提案 §4.6 D-V5-13）：异常处理是真缺口 ——
 * 现状只有 osal_panic + startup 的 Default_Handler 死循环，没有现场留存。
 *
 * 本模块只做三件事，都是"故障之后还来得及做"的：
 *   1. 留现场：panic 时记下文件/行/表达式/uptime/栈帧摘要
 *   2. 记复位原因：下次上电先读出来，判断"这次启动是正常还是从故障恢复"
 *   3. 累计计数：故障次数、最后一次故障可被上层查询
 *
 * 不做：coredump 落盘（依赖 fs 稳定与 flash 驱动，V0.6）、
 * 多任务栈回溯聚合（V0.6）。判据与 ext 一致：不依赖任何 L4 组件。
 */

#ifndef EOS_DIAG_H
#define EOS_DIAG_H

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 复位原因：数值写进保持寄存器（由 board 侧在启动早期设置） */
typedef enum {
    EOS_RESET_UNKNOWN   = 0,
    EOS_RESET_POWER_ON  = 1,
    EOS_RESET_PIN       = 2,
    EOS_RESET_SOFTWARE  = 3,
    EOS_RESET_WATCHDOG  = 4,
    EOS_RESET_PANIC     = 5,   /* 上次是断言/异常退出 */
    EOS_RESET_BROWNOUT  = 6
} eos_reset_reason_t;

#ifndef EOS_DIAG_BT_MAX
#define EOS_DIAG_BT_MAX 8   /* 现场保留的栈帧数；V0.9 三性：编译期可覆盖（默认 8） */
#endif

typedef struct {
    const char *file;      /* 静态字符串，不拷贝 */
    int         line;
    const char *expr;
    uint32_t    uptime_ms;
    uint32_t    fault_count;             /* 第几次故障（从 1 开始） */
    uint32_t    bt[EOS_DIAG_BT_MAX];     /* 栈帧（可能为空，取决于编译选项） */
    uint8_t     bt_depth;
    uint8_t     reason;                  /* eos_reset_reason_t */
} eos_diag_fault_t;

void eos_diag_init(void);

/* 由 kernel/support/security/panic.c 弱引用调用（链接进来就生效） */
void eos_diag_on_panic(const char *file, int line, const char *expr);

/* 记录一次非断言类故障（HardFault 钩子、看门狗超时等）：bt 可为 NULL */
void eos_diag_on_fault(eos_reset_reason_t reason, const uint32_t *bt, uint8_t depth);

uint32_t                eos_diag_fault_count(void);
const eos_diag_fault_t *eos_diag_last_fault(void);      /* 无故障返回 NULL */

void               eos_diag_set_reset_reason(eos_reset_reason_t r);
eos_reset_reason_t eos_diag_reset_reason(void);

const char *eos_diag_reset_reason_str(eos_reset_reason_t r);

#ifdef __cplusplus
}
#endif

#endif /* EOS_DIAG_H */
