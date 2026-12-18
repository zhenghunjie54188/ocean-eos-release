/*
 * test_cap.c —— 能力查询验证
 *
 * 关键点：能力是"声称"还是"事实"，只能靠 query 结果与预期比对来确认。
 * native 端口明确不提供 PRIO 与 ISR_API，这里就把这两条钉死——
 * 哪天有人误加了能力位，这条用例会红。
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "fnd_cap.h"
#include "fnd_err.h"
#include "samgr.h"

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

static const int g_fake_iface = 1;

/* ═════════════ C1 能力位与 native 声明一致 ═════════════ */

static void test_caps(void)
{
    t_begin("C1 能力位与端口声明一致");

    /* native 端口：有 PREEMPT / BLOCKING / TIMER / STAT；无 PRIO / ISR_API */
    CHECK(fnd_cap_has(FND_CAP_PREEMPT) == 1, "native 应有 PREEMPT");
    CHECK(fnd_cap_has(FND_CAP_BLOCKING) == 1, "native 应有 BLOCKING");
    CHECK(fnd_cap_has(FND_CAP_TIMER) == 1, "native 应有 TIMER");
    CHECK(fnd_cap_has(FND_CAP_STAT) == 1, "native 应有 STAT");

    /* 这两条是 native 的已知降级，必须如实为 0 */
    CHECK(fnd_cap_has(FND_CAP_PRIO) == 0, "native 不该声明 PRIO（SCHED_OTHER 下不生效）");
    CHECK(fnd_cap_has(FND_CAP_ISR_API) == 0, "native 不该声明 ISR_API（无中断上下文）");

    t_pass();
}

/* ═════════════ C2 require 的早失败行为 ═════════════ */

static void test_require(void)
{
    t_begin("C2 require 早失败");

    CHECK(fnd_cap_require(FND_CAP_BLOCKING, "net 依赖阻塞语义") == FND_OK,
          "已有能力应通过");

    int rc = fnd_cap_require(FND_CAP_PRIO, "实时任务依赖优先级");
    CHECK(rc == FND_E_UNSUP, "缺能力应返回 FND_E_UNSUP，实得 %d", rc);

    /* why 为 NULL 也不能崩（日志里会显示"未说明"） */
    CHECK(fnd_cap_require(FND_CAP_ISR_API, NULL) == FND_E_UNSUP, "缺能力应失败");

    t_pass();
}

/* ═════════════ C3 名称与掩码 ═════════════ */

static void test_names(void)
{
    t_begin("C3 能力名与掩码");

    CHECK(strcmp(fnd_cap_name(FND_CAP_BLOCKING), "BLOCKING") == 0, "名称映射错");
    CHECK(strcmp(fnd_cap_name(FND_CAP_ISR_API), "ISR_API") == 0, "名称映射错");
    CHECK(strcmp(fnd_cap_name((fnd_cap_t)99), "?") == 0, "未知能力应返回 ?");

    uint32_t m = fnd_cap_mask();
    CHECK(m != 0, "掩码不该为 0");
    CHECK((m & (1u << FND_CAP_BLOCKING)) != 0, "掩码里应有 BLOCKING 位");

    t_pass();
}

/* ═════════════ C4 资源存在性（不产生副作用）═════════════ */

static void test_resources(void)
{
    t_begin("C4 资源存在性查询");

    samgr_reset();

    CHECK(fnd_cap_has_service("net", "net_iface") == 0, "未注册的服务不该存在");
    CHECK(fnd_cap_has_role("no.such.role") == 0, "不存在的角色不该存在");

    const samgr_sa_desc_t svc = {
        .name = "net", .iface_type = "net_iface", .iface = &g_fake_iface,
    };
    CHECK(samgr_register_ready(&svc) == FND_OK, "注册失败");

    CHECK(fnd_cap_has_service("net", "net_iface") == 1, "已注册服务应存在");
    CHECK(fnd_cap_has_service("net", "other") == 0, "类型不符不该算存在");
    CHECK(fnd_cap_has_service(NULL, "x") == 0, "NULL 参数应返回 0");

    samgr_reset();
    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== Foundation 能力查询验证 ===\n");
    printf("osal_caps() = 0x%08X\n\n", fnd_cap_mask());

    test_caps();
    test_require();
    test_names();
    test_resources();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
