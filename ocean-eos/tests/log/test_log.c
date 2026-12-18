/*
 * test_proto_log.c —— log 组件验证
 *
 * 用 log_init_ex(level, 0) 不启动输出线程：丢弃策略必须是**确定**的，
 * 有后台线程就没法断言"到底该丢哪一条"。线程本身的正确性由 eos_app 冒烟覆盖。
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "log.h"
#include "driver_framework.h"        /* T11：验证 HDF 日志确实走本组件 */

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

/* ─────────── 内存后端 ─────────── */

static char   g_out[8192];
static size_t g_out_len;
static int    g_out_fail;          /* 置 1 模拟后端故障 */

static int mem_sink(const char *buf, size_t len)
{
    if (g_out_fail) return -1;
    if (g_out_len + len >= sizeof(g_out)) return -1;
    memcpy(g_out + g_out_len, buf, len);
    g_out_len += len;
    g_out[g_out_len] = '\0';
    return (int)len;
}

static void out_clear(void) { g_out_len = 0; g_out[0] = '\0'; g_out_fail = 0; }

static int count_substr(const char *hay, const char *needle)
{
    int n = 0;
    size_t nl = strlen(needle);
    for (const char *p = hay; (p = strstr(p, needle)) != NULL; p += nl) n++;
    return n;
}

/* ═════════════ T1 级别过滤 ═════════════ */

static void test_level_filter(void)
{
    t_begin("T1 级别过滤");

    log_reset();
    log_set_sink(mem_sink);
    log_set_level(LOG_LVL_WARN);
    out_clear();

    CHECK(LOG_INFO("t", "should be filtered") == LOG_OK, "被过滤的日志应返回 OK（不算错误）");
    CHECK(LOG_DEBUG("t", "should be filtered") == LOG_OK, "同T1 DEBUG");

    log_flush();
    CHECK(g_out_len == 0, "低于级别的日志竟然输出了 %u 字节", (unsigned)g_out_len);

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.total == 0, "被过滤的日志不该计入 total（实为 %u）", (unsigned)st.total);

    CHECK(LOG_ERROR("t", "must pass") == LOG_OK, "ERROR 应通过");
    log_flush();
    CHECK(count_substr(g_out, "must pass") == 1, "ERROR 未输出");

    t_pass();
}

/* ═════════════ T2 格式与内容 ═════════════ */

static void test_format(void)
{
    t_begin("T2 格式与内容");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    CHECK(LOG_INFO("net", "conn=%u state=%s", 3u, "up") == LOG_OK, "写入失败");
    log_flush();

    CHECK(strstr(g_out, "[I]net: ") != NULL, "缺少级别与 tag 前缀：%s", g_out);
    CHECK(strstr(g_out, "conn=3 state=up") != NULL, "格式化结果不对：%s", g_out);
    CHECK(g_out[g_out_len - 1] == '\n', "末尾缺换行");

    t_pass();
}

/* ═════════════ T3 DEBUG 75% 水位让路 ═════════════ */

static void test_debug_watermark(void)
{
    t_begin("T3 DEBUG 在 75% 水位丢弃");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    /* 先填到 75% - 1（不触发丢弃） */
    uint32_t fill = (LOG_RING_DEPTH * 3u) / 4u - 1u;
    for (uint32_t i = 0; i < fill; i++)
        CHECK(LOG_INFO("f", "fill %u", (unsigned)i) == LOG_OK, "填充失败 @%u", (unsigned)i);

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.dropped_debug == 0, "未到水位就丢了 DEBUG");

    CHECK(LOG_DEBUG("d", "early") == LOG_OK, "水位以下 DEBUG 应通过");

    /* 再填一条到达 75%，之后 DEBUG 必须被丢 */
    CHECK(LOG_INFO("f", "fill more") == LOG_OK, "再填一条失败");
    int rc = LOG_DEBUG("d", "late");
    CHECK(rc != LOG_OK, "达到 75% 水位后 DEBUG 仍被接受（应返回负值）");

    log_get_stat(&st);
    CHECK(st.dropped_debug == 1, "DEBUG 丢弃计数应为 1，实为 %u", (unsigned)st.dropped_debug);

    t_pass();
}

/* ═════════════ T4 满队列丢 INFO ═════════════ */

static void test_info_drop_when_full(void)
{
    t_begin("T4 队列满时丢 INFO 并计数");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    for (uint32_t i = 0; i < LOG_RING_DEPTH; i++)
        CHECK(LOG_INFO("f", "x%u", (unsigned)i) == LOG_OK, "填充失败 @%u", (unsigned)i);

    int rc = LOG_INFO("f", "overflow");
    CHECK(rc != LOG_OK, "队列满时 INFO 应被丢弃");

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.dropped_info == 1, "INFO 丢弃计数应为 1，实为 %u", (unsigned)st.dropped_info);
    CHECK(st.now == LOG_RING_DEPTH, "队列长度应保持 %u", (unsigned)LOG_RING_DEPTH);

    t_pass();
}

/* ═════════════ T5 WARN 挤掉最旧 ═════════════ */

static void test_warn_evicts_oldest(void)
{
    t_begin("T5 WARN 挤掉最旧一条");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    for (uint32_t i = 0; i < LOG_RING_DEPTH; i++)
        CHECK(LOG_INFO("f", "n%u", (unsigned)i) == LOG_OK, "填充失败 @%u", (unsigned)i);

    CHECK(LOG_WARN("w", "newest") == LOG_OK, "队列满时 WARN 应挤掉旧条目而不是被丢");

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.evicted == 1, "挤掉计数应为 1，实为 %u", (unsigned)st.evicted);
    CHECK(st.dropped_warn == 0, "WARN 不该被丢");
    CHECK(st.now == LOG_RING_DEPTH, "队列长度不变");

    log_flush();
    CHECK(strstr(g_out, "newest") != NULL, "WARN 没进队列");
    CHECK(strstr(g_out, "n0 ") == NULL, "最旧那条 n0 应已被挤掉");

    t_pass();
}

/* ═════════════ T6 ERROR 旁路 ═════════════ */

static void test_error_bypass(void)
{
    t_begin("T6 ERROR 在满队列时同步直写");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    for (uint32_t i = 0; i < LOG_RING_DEPTH; i++)
        CHECK(LOG_INFO("f", "x%u", (unsigned)i) == LOG_OK, "填充失败 @%u", (unsigned)i);

    CHECK(LOG_ERROR("e", "critical") == LOG_OK, "ERROR 不得失败");

    /* 关键：还没 flush，ERROR 就必须已经到达后端 */
    CHECK(strstr(g_out, "critical") != NULL, "ERROR 未走同步旁路（还在队列里）");

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.fatal == 0, "后端可用时不该记 fatal");

    t_pass();
}

/* ═════════════ T7 输出顺序 ═════════════ */

static void test_order(void)
{
    t_begin("T7 flush 保持写入顺序");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    for (uint32_t i = 0; i < 5; i++)
        CHECK(LOG_INFO("o", "seq%u", (unsigned)i) == LOG_OK, "写入失败 @%u", (unsigned)i);

    log_flush();

    const char *p0 = strstr(g_out, "seq0");
    const char *p4 = strstr(g_out, "seq4");
    CHECK(p0 != NULL && p4 != NULL, "缺少条目");
    CHECK(p0 < p4, "输出顺序与写入顺序不一致");

    t_pass();
}

/* ═════════════ T8 统计自洽 ═════════════ */

static void test_stat_consistency(void)
{
    t_begin("T8 统计自洽");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    LOG_INFO("a", "1");
    LOG_WARN("a", "2");
    LOG_ERROR("a", "3");
    log_flush();

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.total == 3, "total 应为 3，实为 %u", (unsigned)st.total);
    CHECK(st.now == 0, "flush 后队列应为空，实为 %u", (unsigned)st.now);
    CHECK(count_substr(g_out, "[I]") == 1 && count_substr(g_out, "[W]") == 1 &&
          count_substr(g_out, "[E]") == 1, "输出条数不符");

    t_pass();
}

/* ═════════════ T9 无后端不崩 ═════════════ */

static void test_no_sink(void)
{
    t_begin("T9 无后端不崩溃");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    log_set_sink(NULL);

    CHECK(LOG_INFO("a", "no sink") == LOG_OK, "无后端时写 INFO 不应崩");

    /* ERROR 只有在队列满时才走同步旁路；旁路是唯一会记 fatal 的路径。
       所以这里必须先填满，否则测的是"正常入队"，断言必然落空。 */
    for (uint32_t i = 0; i < LOG_RING_DEPTH; i++)
        (void)LOG_INFO("f", "x%u", (unsigned)i);

    CHECK(LOG_ERROR("a", "no sink error") == LOG_OK, "无后端时写 ERROR 不应崩");

    log_flush();      /* 不应崩 */

    log_stat_t st;
    log_get_stat(&st);
    CHECK(st.fatal >= 1, "无后端时 ERROR 应计入 fatal（实为 %u）", (unsigned)st.fatal);

    log_set_sink(mem_sink);
    t_pass();
}

/* ═════════════ T10 超长截断 ═════════════ */

static void test_truncation(void)
{
    t_begin("T10 超长消息截断而非溢出");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    char big[600];
    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';

    CHECK(LOG_INFO("big", "%s", big) == LOG_OK, "超长消息写入失败");
    log_flush();

    /* 单条上限 = 前缀 + 正文 + 换行，且必须有换行（被截断也要完整） */
    CHECK(g_out_len <= LOG_MSG_MAX + 12u, "输出长度 %u 超出单条上限", (unsigned)g_out_len);
    CHECK(count_substr(g_out, "\n") == 1, "被截断的消息应仍有一条换行");

    /* 后端还活着：再写一条正常消息必须完整 */
    out_clear();
    CHECK(LOG_INFO("ok", "after") == LOG_OK, "截断后写入失败");
    log_flush();
    CHECK(strstr(g_out, "after") != NULL, "截断后组件状态异常");

    t_pass();
}

/* ═════════════ T11 HDF 日志走本组件（V0.4 W0）═════════════ */

static void test_hdf_backend(void)
{
    t_begin("T11 HDF 日志接入（后端注入真正生效）");

    log_reset();
    log_set_level(LOG_LVL_DEBUG);
    out_clear();

    /* log_init_ex 已自动接管；这里显式再调一次，确认该接口可重复调用且幂等 */
    log_attach_hdf();

    hdf_log_emit(1, "hdf", "probe %s 失败 rc=%d", "/dev/x", -105);
    log_flush();

    CHECK(strstr(g_out, "[E]hdf: ") != NULL, "HDF 日志缺少级别/tag 前缀：%s", g_out);
    CHECK(strstr(g_out, "probe /dev/x 失败 rc=-105") != NULL, "HDF 正文未原样透传：%s", g_out);

    /* 正文里带 % 时不得被二次解释（HDF 报错常带寄存器值，最容易踩） */
    out_clear();
    hdf_log_emit(2, "hdf", "cap=100%% bus=%s", "i2c0");
    log_flush();
    CHECK(strstr(g_out, "cap=100% bus=i2c0") != NULL, "百分号被二次解释：%s", g_out);

    /* 级别映射：HDF 3（INFO）不得落成 ERROR */
    out_clear();
    hdf_log_emit(3, "hdf", "ready");
    log_flush();
    CHECK(strstr(g_out, "[I]hdf: ready") != NULL, "INFO 级别映射错误：%s", g_out);

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== log 组件验证 ===\n");
    printf("RING_DEPTH=%u  MSG_MAX=%u  单条 RAM≈%u B\n\n",
           (unsigned)LOG_RING_DEPTH, (unsigned)LOG_MSG_MAX,
           (unsigned)(LOG_MSG_MAX + 8u));

    /* 不启动线程：丢弃策略必须可确定断言 */
    if (log_init_ex(LOG_LVL_DEBUG, 0) != LOG_OK) {
        printf("log_init_ex 失败\n");
        return 1;
    }
    log_set_sink(mem_sink);

    test_level_filter();
    test_format();
    test_debug_watermark();
    test_info_drop_when_full();
    test_warn_evicts_oldest();
    test_error_bypass();
    test_order();
    test_stat_consistency();
    test_no_sink();
    test_truncation();
    test_hdf_backend();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
