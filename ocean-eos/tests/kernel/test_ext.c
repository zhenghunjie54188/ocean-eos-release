/*
 * test_ext.c —— 内核扩展与通用支撑的用例（ext/ + utils/ + support/security）
 *
 * 覆盖四件在 V0.5 才有的东西：
 *   1. trace 环：容量、覆盖、按最旧取
 *   2. diag：故障现场留存 + 复位原因
 *   3. backtrace：只验"不崩且不越界"，栈帧内容依赖编译选项，不做断言
 *   4. utils：版本字符串 + 栈魔数三态（未 arm / 完好 / 被踩）
 */

#include <stdio.h>
#include <string.h>

#include "arch_atomic.h"
#include "arch_bits.h"
#include "backtrace.h"
#include "cpup.h"
#include "diag.h"
#include "kal.h"
#include "security.h"
#include "trace.h"
#include "utils.h"

static int g_fail;

#define CHECK(c, m) do {                                                        \
    if (!(c)) { printf("  FAIL %s:%d %s\n", __FILE__, __LINE__, (m)); g_fail++; } \
} while (0)

static void test_trace(void)
{
    eos_trace_init();
    CHECK(eos_trace_available() == 0u, "初始为空");
    CHECK(EOS_TRACE_CAPACITY * sizeof(eos_trace_rec_t) == EOS_TRACE_RING_BYTES,
          "容量 x 记录大小 必须等于环大小");

    eos_trace_put(1u, 10u, 11u, 12u);
    eos_trace_put(2u, 20u, 21u, 22u);
    CHECK(eos_trace_written() == 2u, "写入计数");
    CHECK(eos_trace_available() == 2u, "可用条数");

    eos_trace_rec_t rec;
    CHECK(eos_trace_read(0u, &rec) == 1 && rec.id == 1u && rec.a == 10u, "最旧一条");
    CHECK(eos_trace_read(1u, &rec) == 1 && rec.id == 2u, "第二条");

    /* 写满并溢出：最旧的应被挤掉，最后一条必须是最后写的 */
    for (uint32_t i = 0; i < EOS_TRACE_CAPACITY + 3u; i++) {
        eos_trace_put((uint16_t)(100u + i), i, 0u, 0u);
    }
    CHECK(eos_trace_available() == EOS_TRACE_CAPACITY, "环满后仍是容量条");
    CHECK(eos_trace_written() == 2u + EOS_TRACE_CAPACITY + 3u, "累计计数不清零");
    CHECK(eos_trace_read(EOS_TRACE_CAPACITY - 1u, &rec) == 1 &&
          rec.id == (uint16_t)(100u + EOS_TRACE_CAPACITY + 2u), "最后一条最新");
    CHECK(eos_trace_read(EOS_TRACE_CAPACITY, &rec) == 0, "越界读必须拒");
}

static void test_diag(void)
{
    eos_diag_init();
    CHECK(eos_diag_fault_count() == 0u, "初始无故障");
    CHECK(eos_diag_last_fault() == NULL, "无故障时返回 NULL");

    eos_diag_set_reset_reason(EOS_RESET_WATCHDOG);
    CHECK(eos_diag_reset_reason() == EOS_RESET_WATCHDOG, "复位原因可写可读");
    CHECK(strcmp(eos_diag_reset_reason_str(EOS_RESET_WATCHDOG), "watchdog") == 0,
          "复位原因字符串");

    eos_diag_on_panic("x.c", 42, "p != NULL");
    const eos_diag_fault_t *f = eos_diag_last_fault();
    CHECK(f != NULL, "panic 后应有现场");
    if (f != NULL) {
        CHECK(f->line == 42, "记录行号");
        CHECK(f->fault_count == 1u, "第几次故障");
        CHECK(f->reason == EOS_RESET_PANIC, "原因应为 panic");
        CHECK(strcmp(f->expr, "p != NULL") == 0, "记录表达式");
    }

    uint32_t bt[2] = { 0x1000u, 0x2000u };
    eos_diag_on_fault(EOS_RESET_BROWNOUT, bt, 2u);
    f = eos_diag_last_fault();
    CHECK(f != NULL && f->bt_depth == 2u && f->bt[1] == 0x2000u, "外部栈帧入档");
    CHECK(eos_diag_fault_count() == 2u, "累计两次");
}

static void test_backtrace(void)
{
    uint32_t frames[8];
    CHECK(eos_backtrace_capture(NULL, 4u) == 0u, "空缓冲返回 0");
    CHECK(eos_backtrace_capture(frames, 0u) == 0u, "max=0 返回 0");
    uint32_t n = eos_backtrace_capture(frames, 8u);
    CHECK(n <= 8u, "深度不越界");
    /* 不断言 n > 0：-O2 省略帧指针时 trace 只有 1 层，断言会误报 */

    /* 扫栈兜底（W2）：只验"不崩、不越界、参数防御"，内容不精确定位 */
    uint32_t stack[64];
    CHECK(eos_backtrace_capture_scan(NULL, 8u, stack, stack + 64u) == 0u, "空缓冲");
    CHECK(eos_backtrace_capture_scan(frames, 8u, NULL, stack + 64u) == 0u, "空栈下界");
    CHECK(eos_backtrace_capture_scan(frames, 8u, stack, stack) == 0u, "空区间");
    uint32_t ns = eos_backtrace_capture_scan(frames, 8u, stack, stack + 64u);
    CHECK(ns <= 8u, "扫栈深度不越界");
}

static void test_arch_primitives(void)
{
    /* 原子：读改写返回新值；cas 返回旧值（== expect 表示成功） */
    volatile uint32_t a = 0u;
    CHECK(arch_atomic_inc(&a) == 1u && a == 1u, "atomic_inc");
    CHECK(arch_atomic_dec(&a) == 0u && a == 0u, "atomic_dec");
    CHECK(arch_atomic_or(&a, 0xF0u) == 0xF0u, "atomic_or");
    CHECK(arch_atomic_and(&a, 0xFFu) == 0xF0u, "atomic_and");
    CHECK(arch_atomic_cas(&a, 0xF0u, 0xAAu) == 0xF0u && a == 0xAAu, "cas 成功");
    CHECK(arch_atomic_cas(&a, 0xF0u, 0xBBu) == 0xAAu && a == 0xAAu, "cas 失败保持");

    /* 位操作：0 输入统一返回 32（约定），其余按定义 */
    CHECK(arch_clz(0u) == 32u && arch_ctz(0u) == 32u, "clz/ctz(0) 约定");
    CHECK(arch_clz(1u) == 31u && arch_ctz(1u) == 0u, "clz/ctz(1)");
    CHECK(arch_clz(0x80000000u) == 0u && arch_ctz(0x80000000u) == 31u, "最高位");
}

static void test_utils_and_cpup(void)
{
    char buf[16];
    const char *v = eos_version_str(buf, sizeof(buf));
    CHECK(v != NULL && v[0] != '\0', "版本串非空");
    CHECK(osal_version() != 0u, "osal_version 非 0");
    CHECK(eos_version_str(NULL, 8u) != NULL, "NULL 缓冲返回空串而不是崩");

    /* 栈魔数三态 */
    uint32_t stack[8] = { 0 };
    CHECK(eos_stack_guard_check(stack, sizeof(stack)) == EOS_STACK_UNARMED,
          "全 0 视为未 arm");
    CHECK(eos_stack_guard_arm(stack, sizeof(stack)) == EOS_STACK_OK, "arm");
    CHECK(eos_stack_guard_check(stack, sizeof(stack)) == EOS_STACK_OK, "完好");
    stack[0] = 0xDEADBEEFu;
    CHECK(eos_stack_guard_check(stack, sizeof(stack)) == EOS_STACK_CLOBBERED, "被踩");
    CHECK(eos_stack_guard_check(NULL, 0u) == EOS_STACK_CLOBBERED, "空指针算异常");

    eos_cpup_init();
    uint16_t pm = 0;
    int rc = eos_cpup_sample(&pm);

    if (eos_cpup_supported() == 0u) {
        /* 本架构没有周期计数器（m33/riscv 是 stub）：必须明确报"不支持"，
           返回 0% 是撒谎 —— 那会让"没实现"看起来像"CPU 空闲"。 */
        CHECK(rc == OSAL_E_NOSYS, "无计数器时必须返回 NOSYS");
        CHECK(pm == 0u, "不支持时不得写出数值");
    } else {
        /* init 已建立基准：首采样就该给值；采样过密时允许 STATE（不清账） */
        CHECK(rc == OSAL_OK || rc == OSAL_E_STATE, "首采样：给值或明确采样过密");
        (void)osal_thread_sleep_us(2000u, NULL);
        rc = eos_cpup_sample(&pm);
        CHECK(rc == OSAL_OK, "隔 2 ms 后再采样必须给值");
        if (rc == OSAL_OK) CHECK(pm <= 1000u, "千分比不越界");
    }
}

int main(void)
{
    test_trace();
    test_diag();
    test_backtrace();
    test_arch_primitives();
    test_utils_and_cpup();

    if (g_fail == 0) { printf("ext: 全部通过\n"); return 0; }
    printf("ext: %d 项失败\n", g_fail);
    return 1;
}
