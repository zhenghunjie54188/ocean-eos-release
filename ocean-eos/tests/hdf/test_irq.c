/*
 * test_irq.c —— 中断统一注册验证
 *
 * host 上没有真实中断，所以这里验的是"注册/使能/派发"的语义：
 * 禁用后不派发、未注册时派发失败、重复注册被拒。
 * ARM 上的 NVIC 操作没法在 PC 上验证——那是上板的事，明确写在文件里。
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "driver_framework.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* ─────────── 记录用的处理函数 ─────────── */

static volatile int g_hits;
static volatile uint16_t g_last_irq;
static void *g_last_arg;

static void handler_a(uint16_t irq, void *arg)
{
    g_hits++;
    g_last_irq = irq;
    g_last_arg = arg;
}

static void handler_b(uint16_t irq, void *arg) { (void)irq; (void)arg; g_hits += 10; }

/* ═════════════ I1 注册与重复注册 ═════════════ */

static void test_register(void)
{
    t_begin("I1 注册与重复注册");

    hdf_irq_reset();
    g_hits = 0;

    CHECK(hdf_irq_count() == 0, "复位后计数应为 0");
    CHECK(hdf_irq_register(6, HDF_IRQ_TRIG_RISING, handler_a, (void *)0x1234) == HDF_OK,
          "注册失败");
    CHECK(hdf_irq_count() == 1, "注册后计数应为 1");

    /* 同一 IRQ 重复注册必须被拒：两个处理函数抢一个中断，后果无法预测 */
    CHECK(hdf_irq_register(6, HDF_IRQ_TRIG_FALLING, handler_b, NULL) == HDF_E_STATE,
          "重复注册未被拒绝");

    CHECK(hdf_irq_register(99, HDF_IRQ_TRIG_RISING, handler_a, NULL) == HDF_E_UNSUP,
          "越界 IRQ 未拒绝");
    CHECK(hdf_irq_register(7, HDF_IRQ_TRIG_RISING, NULL, NULL) == HDF_E_INVAL,
          "NULL 处理函数未拒绝");

    CHECK(hdf_irq_unregister(6) == HDF_OK, "注销失败");
    CHECK(hdf_irq_count() == 0, "注销后计数应为 0");
    CHECK(hdf_irq_unregister(6) == HDF_E_NODEV, "重复注销应返回 NODEV");

    t_pass();
}

/* ═════════════ I2 使能/禁用与派发 ═════════════ */

static void test_enable_dispatch(void)
{
    t_begin("I2 使能 / 禁用 / 派发");

    hdf_irq_reset();
    g_hits = 0;
    g_last_irq = 0;
    g_last_arg = NULL;

    CHECK(hdf_irq_register(6, HDF_IRQ_TRIG_RISING, handler_a, (void *)0xABC) == HDF_OK,
          "注册失败");

    /* 注册 != 使能：没使能时不应派发 */
    int rc = hdf_irq_dispatch(6);
    CHECK(rc == HDF_E_STATE, "未使能时派发应返回 STATE，实得 %d", rc);
    CHECK(g_hits == 0, "未使能时竟然调用了处理函数");

    CHECK(hdf_irq_enable(6) == HDF_OK, "使能失败");
    CHECK(hdf_irq_dispatch(6) == HDF_OK, "使能后派发失败");
    CHECK(g_hits == 1, "派发未调用处理函数");
    CHECK(g_last_irq == 6, "传入的 irq 号不对：%u", (unsigned)g_last_irq);
    CHECK(g_last_arg == (void *)0xABC, "arg 未透传");

    /* 禁用后不再派发 */
    CHECK(hdf_irq_disable(6) == HDF_OK, "禁用失败");
    rc = hdf_irq_dispatch(6);
    CHECK(rc == HDF_E_STATE, "禁用后派发应返回 STATE");
    CHECK(g_hits == 1, "禁用后仍调用了处理函数");

    /* 可再次使能 */
    CHECK(hdf_irq_enable(6) == HDF_OK, "再次使能失败");
    CHECK(hdf_irq_dispatch(6) == HDF_OK, "再次使能后派发失败");
    CHECK(g_hits == 2, "再次使能后计数不对");

    t_pass();
}

/* ═════════════ I3 未注册中断 ═════════════ */

static void test_dispatch_unregistered(void)
{
    t_begin("I3 未注册中断派发");

    hdf_irq_reset();
    g_hits = 0;

    CHECK(hdf_irq_dispatch(3) == HDF_E_NODEV, "未注册的 IRQ 派发应返回 NODEV");
    CHECK(g_hits == 0, "未注册却调用了处理函数");

    CHECK(hdf_irq_enable(3) == HDF_E_NODEV, "对未注册 IRQ 使能应返回 NODEV");
    CHECK(hdf_irq_disable(3) == HDF_E_NODEV, "对未注册 IRQ 禁用应返回 NODEV");

    /* hdf_irq_clear 对未注册的 IRQ 不应崩（它只是写挂起位） */
    hdf_irq_clear(3);

    t_pass();
}

/* ═════════════ I4 多路共存 ═════════════ */

static void test_multiple(void)
{
    t_begin("I4 多路中断共存");

    hdf_irq_reset();
    g_hits = 0;

    CHECK(hdf_irq_register(5, HDF_IRQ_TRIG_RISING,  handler_a, NULL) == HDF_OK, "注册 5 失败");
    CHECK(hdf_irq_register(6, HDF_IRQ_TRIG_FALLING, handler_b, NULL) == HDF_OK, "注册 6 失败");
    CHECK(hdf_irq_register(7, HDF_IRQ_TRIG_BOTH,    handler_a, NULL) == HDF_OK, "注册 7 失败");
    CHECK(hdf_irq_count() == 3, "计数应为 3，实为 %u", (unsigned)hdf_irq_count());

    CHECK(hdf_irq_enable(5) == HDF_OK, "使能 5 失败");
    CHECK(hdf_irq_enable(6) == HDF_OK, "使能 6 失败");
    /* 7 故意不使能 */

    CHECK(hdf_irq_dispatch(5) == HDF_OK, "派发 5 失败");
    CHECK(hdf_irq_dispatch(6) == HDF_OK, "派发 6 失败");
    CHECK(hdf_irq_dispatch(7) == HDF_E_STATE, "7 未使能却被派发");

    CHECK(g_hits == 11, "命中数应为 1+10=11，实为 %d", g_hits);

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== HDF 中断注册验证 ===\n");
    printf("注意：NVIC 实际操作只能在 ARM 上验证，本用例只验语义\n\n");

    test_register();
    test_enable_dispatch();
    test_dispatch_unregistered();
    test_multiple();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
