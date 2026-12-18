/*
 * fault.c —— 故障现场留存（kernel/components/diag）
 *
 * 设计约束（照 ext 的入选标准）：
 *   1. 不依赖任何 L4 组件（不写 flash、不打 log 组件）—— 只用 kal + utils
 *   2. 能整体裁掉：裁掉后 panic 仍能打印并停机，只是没有 last_fault 可查
 *   3. 故障路径里可用：只写静态结构，不 malloc、不打格式化（除 str 查询）
 *
 * 为什么只留"最后一次"而不是环：故障现场的价值在"最近一次"，保留历史
 * 需要序列化与容量管理；需要历史时接 trace 环（ext/trace 已经在了）。
 */

#include <string.h>

#include "diag.h"
#include "kal.h"

static eos_diag_fault_t g_last;
static uint32_t         g_fault_count;
static uint8_t          g_has_fault;
static eos_reset_reason_t g_reason = EOS_RESET_UNKNOWN;

void eos_diag_init(void)
{
    (void)memset(&g_last, 0, sizeof(g_last));
    g_fault_count = 0u;
    g_has_fault = 0u;
    /* reset_reason 不清：它由 board 侧在启动早期写入，init 晚于它 */
}

static void record(const char *file, int line, const char *expr,
                   eos_reset_reason_t reason, const uint32_t *bt, uint8_t depth)
{
    osal_crit_key_t k = osal_crit_enter();

    g_fault_count++;
    g_last.file   = file;
    g_last.line   = line;
    g_last.expr   = expr;
    g_last.uptime_ms = (uint32_t)osal_time_ms();
    g_last.fault_count = g_fault_count;
    g_last.reason = (uint8_t)reason;
    g_last.bt_depth = 0u;

    if (bt != NULL && depth > 0u) {
        uint8_t n = (depth > EOS_DIAG_BT_MAX) ? (uint8_t)EOS_DIAG_BT_MAX : depth;
        for (uint8_t i = 0u; i < n; i++) g_last.bt[i] = bt[i];
        g_last.bt_depth = n;
    }
    g_has_fault = 1u;
    g_reason = reason;

    osal_crit_exit(k);
}

void eos_diag_on_panic(const char *file, int line, const char *expr)
{
    record(file, line, expr, EOS_RESET_PANIC, NULL, 0u);
}

void eos_diag_on_fault(eos_reset_reason_t reason, const uint32_t *bt, uint8_t depth)
{
    record(NULL, 0, NULL, reason, bt, depth);
}

uint32_t eos_diag_fault_count(void) { return g_fault_count; }

const eos_diag_fault_t *eos_diag_last_fault(void)
{
    return (g_has_fault != 0u) ? &g_last : NULL;
}

void eos_diag_set_reset_reason(eos_reset_reason_t r) { g_reason = r; }
eos_reset_reason_t eos_diag_reset_reason(void) { return g_reason; }

const char *eos_diag_reset_reason_str(eos_reset_reason_t r)
{
    switch (r) {
    case EOS_RESET_POWER_ON: return "power-on";
    case EOS_RESET_PIN:      return "pin";
    case EOS_RESET_SOFTWARE: return "software";
    case EOS_RESET_WATCHDOG: return "watchdog";
    case EOS_RESET_PANIC:    return "panic";
    case EOS_RESET_BROWNOUT: return "brownout";
    default:                 return "unknown";
    }
}
