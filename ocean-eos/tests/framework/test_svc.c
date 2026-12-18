/*
 * test_svc.c —— 服务对接层（V0.8 / V8-15 / V8-20）
 *
 * 覆盖：未注册 NODEV · iface 不匹配 NOOPS · caps 不足 PERM（含 caps==0 语义）·
 *       缓存命中与 svc_put · 状态变化后缓存失效并重取 · 按名取 · 缓存满 NOMEM
 */

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>

#include "fnd_err.h"
#include "samgr.h"
#include "svc.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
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

static int g_iface_a = 0xAAAA;
static int g_iface_b = 0xBBBB;
static int g_starts, g_stops;

static int svc_start(void *ctx) { (void)ctx; g_starts++; return FND_OK; }
static int svc_stop(void *ctx)  { (void)ctx; g_stops++; return FND_OK; }
static const samgr_ops_t g_ops = { svc_start, svc_stop, NULL };

#define TID 0x0F01u

static void reset_all(void)
{
    samgr_reset();
    svc_reset();
    g_starts = g_stops = 0;
}

static int register_one(samgr_id_t id, const char *name, const char *iface_type,
                        const void *iface, uint32_t caps, int ready)
{
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = id;
    d.name       = name;
    d.iface_type = iface_type;
    d.stage      = (uint8_t)SAMGR_STAGE_READY;
    d.flags      = 0;
    d.iface      = iface;
    d.caps       = caps;
    d.ops        = ready ? NULL : &g_ops;
    return ready ? samgr_register_ready(&d) : samgr_register(&d);
}

static void test_basic_errors(void)
{
    t_begin("S1 参数 / 未注册 / iface / caps / 缓存命中");

    reset_all();

    const void *out = &g_iface_a;
    CHECK(svc_get(0, "x", 0, &out) == FND_E_INVAL, "id=0 应 INVAL");
    CHECK(svc_get(1, NULL, 0, &out) == FND_E_INVAL, "iface NULL 应 INVAL");
    CHECK(svc_get(1, "x", 0, NULL) == FND_E_INVAL, "out NULL 应 INVAL");
    CHECK(svc_get(0x0E99u, "x", 0, &out) == FND_E_NODEV, "未注册应 NODEV");

    CHECK(register_one(TID, "svc.test", "svc_iface", &g_iface_a, 0x03u, 0) == FND_OK,
          "注册失败");

    /* iface 不匹配 → NOOPS */
    CHECK(svc_get(TID, "wrong_iface", 0, &out) == FND_E_NOOPS, "iface 不匹配应 NOOPS");
    CHECK(out == &g_iface_a || out == NULL, "失败时 out 不应指向别的接口");

    /* caps：need=0 不校验；子集通过；超出 PERM */
    CHECK(svc_get(TID, "svc_iface", 0, &out) == FND_OK, "need_caps=0 应通过");
    CHECK(out == &g_iface_a, "返回接口不对");
    CHECK(svc_get(TID, "svc_iface", 0x01u, &out) == FND_OK, "子集 caps 应通过");
    CHECK(svc_get(TID, "svc_iface", 0x04u, &out) == FND_E_PERM, "caps 不足应 PERM");

    /* 缓存命中：重复取不新增缓存项 */
    CHECK(svc_count() == 1u, "缓存项应为 1，实为 %u", (unsigned)svc_count());
    CHECK(svc_get(TID, "svc_iface", 0x02u, &out) == FND_OK, "命中缓存应通过");
    CHECK(svc_count() == 1u, "重复 get 不应新增缓存项");

    /* svc_put */
    CHECK(svc_put(TID) == FND_OK, "svc_put 失败");
    CHECK(svc_put(TID) == FND_E_NOOPS, "重复 svc_put 应 NOOPS");
    CHECK(svc_count() == 0u, "put 后缓存应为空");

    /* caps==0 的服务：need!=0 → PERM；need==0 → OK */
    reset_all();
    CHECK(register_one(0x0F02u, "svc.nocap", "nocap_iface", &g_iface_b, 0u, 1) == FND_OK,
          "注册失败");
    const void *out2 = NULL;
    CHECK(svc_get(0x0F02u, "nocap_iface", 0x01u, &out2) == FND_E_PERM,
          "服务 caps=0 且 need!=0 应 PERM");
    CHECK(svc_get(0x0F02u, "nocap_iface", 0u, &out2) == FND_OK && out2 == &g_iface_b,
          "服务 caps=0 且 need=0 应通过");

    t_pass();
}

static void test_name_lookup(void)
{
    t_begin("S2 按名取（svc_get_by_name）");

    reset_all();
    CHECK(register_one(TID, "svc.named", "named_iface", &g_iface_a, 0x01u, 1) == FND_OK,
          "注册失败");

    const void *out = NULL;
    CHECK(svc_get_by_name("svc.named", "named_iface", 0x01u, &out) == FND_OK &&
          out == &g_iface_a, "按名取失败");
    CHECK(svc_get_by_name("no.such", "named_iface", 0, &out) == FND_E_NODEV,
          "未知名字应 NODEV");
    CHECK(svc_get_by_name("svc.named", "other_iface", 0, &out) == FND_E_NOOPS,
          "按名 iface 不匹配应 NOOPS");

    t_pass();
}

static void test_cache_invalidate(void)
{
    t_begin("S3 状态变化后缓存失效并重取（E-1 / V8-20）");

    reset_all();
    CHECK(register_one(TID, "svc.cache", "cache_iface", &g_iface_a, 0x01u, 0) == FND_OK,
          "注册失败");

    const void *out = NULL;
    CHECK(svc_get(TID, "cache_iface", 0, &out) == FND_OK && out == &g_iface_a,
          "首次取失败");
    CHECK(svc_count() == 1u, "应产生 1 条缓存");
    CHECK(g_starts == 1, "懒启动应执行一次");

    /* 服务 stop：状态变化 → 订阅回调清掉缓存项 */
    CHECK(samgr_stop(TID) == FND_OK, "stop 失败");
    CHECK(g_stops == 1, "on_stop 应执行");
    CHECK(svc_count() == 0u, "状态变化后缓存应失效（实为 %u 项）", (unsigned)svc_count());

    /* 再取：samgr_get 懒启动把 STOPPED 拉起，重新缓存 */
    CHECK(svc_get(TID, "cache_iface", 0, &out) == FND_OK && out == &g_iface_a,
          "失效后重取失败");
    CHECK(g_starts == 2, "应重新启动一次");
    CHECK(svc_count() == 1u, "重取后应重新缓存");

    t_pass();
}

static void test_cache_full(void)
{
    t_begin("S4 缓存满返回 NOMEM");

    reset_all();
    static int ifaces[SVC_MAX + 1];
    static char names[SVC_MAX + 1][8];

    for (uint32_t i = 0; i < SVC_MAX + 1u; i++) {
        ifaces[i] = (int)i;
        snprintf(names[i], sizeof(names[i]), "s%u", (unsigned)i);
        CHECK(register_one((samgr_id_t)(0x0F10u + i), names[i], "full_iface",
                           &ifaces[i], 0u, 1) == FND_OK, "注册第 %u 个失败", (unsigned)i);
    }

    const void *out = NULL;
    for (uint32_t i = 0; i < SVC_MAX; i++) {
        CHECK(svc_get((samgr_id_t)(0x0F10u + i), "full_iface", 0, &out) == FND_OK &&
              out == &ifaces[i], "第 %u 个应成功", (unsigned)i);
    }
    CHECK(svc_count() == SVC_MAX, "缓存应满（%u）", (unsigned)svc_count());
    CHECK(svc_get((samgr_id_t)(0x0F10u + SVC_MAX), "full_iface", 0, &out) == FND_E_NOMEM,
          "缓存满应返回 NOMEM");

    t_pass();
}

int main(void)
{
    printf("=== svc 服务对接层（V0.8）===\n");

    test_basic_errors();
    test_name_lookup();
    test_cache_invalidate();
    test_cache_full();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
