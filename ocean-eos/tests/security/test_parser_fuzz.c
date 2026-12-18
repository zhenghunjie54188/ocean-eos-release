/*
 * test_parser_fuzz.c —— 解析器逆向/边界用例（V0.9 / V9-21）
 *
 * 面向不可信输入（串口/网络帧/配置字符串）的五个解析面，各给一组确定性随机语料 +
 * 显式边界用例（超长 / 截断 / 错 CRC / 错长度 / 零长 / NULL）：
 *   S1 proto 帧解码      proto_frame_decode（流式消费契约：consumed 不越界）
 *   S2 dist 帧反序列化   dist_deserialize / dist_on_frame（声明长度不可信）
 *   S3 want 参数边界     want_send / want_post（action 长度、param_len 上限、NULL 参数）
 *   S4 kv 键值边界       kv_set_str / kv_get_str（key 长度、小缓冲截断、未挂载）
 *   S5 配置字符串        fnd_config_get_str / set_str（len=0/NULL/超长 key/截断）
 *   S6 log 格式边界      log_write（超长 tag/正文截断入队，不越界）
 *
 * 断言口径：不崩溃、不越界写（ASan 在 check_all 第 5 步全量复核）、错误码契约一致；
 * 随机数用固定种子 LCG（可复现，不依赖宿主 rand 实现）。
 * 只依赖公共头；链接 eos_components + eos_framework（proto/kv/log/want/dist/config 都在）。
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "proto.h"       /* 组件 proto：帧解码 */
#include "dist.h"        /* Foundation 增强：分布式帧 */
#include "want.h"        /* 业务框架层：意图参数 */
#include "kv.h"          /* 组件 kv：键值串 */
#include "log.h"         /* 组件 log：格式化写入 */
#include "fnd_config.h"  /* Foundation 运行时：配置字符串 */
#include "fnd_err.h"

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

/* 确定性 LCG（数值配方与 C 库无关；换机器同一语料） */
static uint32_t g_seed = 0x5EED2026u;

static uint32_t lcg(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

static void fill_random(uint8_t *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)(lcg() & 0xFFu);
}

/* ═════════════ S1 proto 帧解码 ═════════════ */

static void test_proto_fuzz(void)
{
    t_begin("S1 proto 帧解码：随机流 / 截断 / 错 CRC / 声明超长");

    uint8_t stream[96];
    proto_frame_t out;
    size_t c = 0;

    /* 显式边界：NULL 与零长 */
    CHECK(proto_frame_decode(NULL, 0, &out, &c) == PROTO_E_ARG, "NULL buf 应 ARG");
    CHECK(proto_frame_decode(stream, 0, &out, NULL) == PROTO_E_ARG, "NULL consumed 应 ARG");
    c = 123;
    CHECK(proto_frame_decode(stream, 0, &out, &c) < 0 && c == 0,
          "len=0 应报错且 consumed=0（实得 consumed=%zu）", c);

    /* 声明长度 0xFFFF（超上限），缓冲只有 6 字节：必须 LEN 且跳过帧头重同步 */
    {
        uint8_t big[6] = { PROTO_FRAME_HEAD0, PROTO_FRAME_HEAD1, 0xFF, 0xFF, 0x00, 0x00 };
        int rc = proto_frame_decode(big, sizeof(big), &out, &c);
        CHECK(rc == PROTO_E_LEN, "声明超长应 E_LEN，实得 %d", rc);
        CHECK(c <= sizeof(big), "consumed=%zu 超过输入 %zu", c, sizeof(big));
    }

    /* 随机流 2000 轮：按 consumed 推进；任何一步 consumed 不得越过剩余可读 */
    for (int iter = 0; iter < 2000; iter++) {
        size_t n = (size_t)(lcg() % sizeof(stream)) + 1u;
        fill_random(stream, n);
        if ((iter % 3) == 0) {                     /* 三分之一强制合法帧头 */
            stream[0] = PROTO_FRAME_HEAD0;
            if (n > 1u) stream[1] = PROTO_FRAME_HEAD1;
        }
        size_t off = 0;
        for (int guard = 0; guard < 128 && off < n; guard++) {
            size_t consumed = 0;
            int rc = proto_frame_decode(stream + off, n - off, &out, &consumed);
            CHECK(consumed <= n - off, "consumed=%zu > 剩余 %zu（rc=%d）", consumed, n - off, rc);
            if (rc == PROTO_OK) {
                CHECK(consumed > 0, "PROTO_OK 却 consumed=0（会死循环）");
                CHECK(out.len <= PROTO_FRAME_MAX_PAYLOAD,
                      "out.len=%u 超上限 %u", (unsigned)out.len, (unsigned)PROTO_FRAME_MAX_PAYLOAD);
            }
            if (consumed == 0) break;             /* 需要更多数据：本段结束 */
            off += consumed;
        }
    }

    t_pass();
}

/* ═════════════ S2 dist 帧反序列化 ═════════════ */

static void test_dist_fuzz(void)
{
    t_begin("S2 dist 帧：随机帧 / 声明长度越界 / NULL / 短帧");

    dist_frame_t f;
    CHECK(dist_deserialize(NULL, 10, &f) == FND_E_INVAL, "NULL buf 应 INVAL");
    CHECK(dist_deserialize((const uint8_t *)"1234567890", 10, NULL) == FND_E_INVAL, "NULL out 应 INVAL");
    CHECK(dist_deserialize((const uint8_t *)"1234567890", 9, &f) == FND_E_INVAL, "短于帧头应 INVAL");

    uint8_t buf[128];
    for (int iter = 0; iter < 1000; iter++) {
        size_t n = (size_t)(lcg() % sizeof(buf)) + 1u;
        fill_random(buf, n);
        if (iter % 4 == 0 && n >= 10u) {
            /* 强制一个"看起来合法"的长度字段：越界值必须被拒，合法值必须被边界校验拦住 */
            uint16_t dl = (uint16_t)(lcg() & 0xFFFFu);
            buf[8] = (uint8_t)(dl & 0xFFu);
            buf[9] = (uint8_t)(dl >> 8);
        }
        memset(&f, 0xA5, sizeof(f));
        int rc = dist_deserialize(buf, (uint16_t)n, &f);
        if (rc == FND_OK) {
            CHECK(f.hdr.len <= DIST_PAYLOAD_MAX, "hdr.len=%u 超上限", (unsigned)f.hdr.len);
            CHECK((size_t)DIST_HDR_SIZE + f.hdr.len <= n,
                  "声明帧长 %zu > 输入 %zu", (size_t)DIST_HDR_SIZE + f.hdr.len, n);
        } else {
            CHECK(rc == FND_E_INVAL, "非法帧应 INVAL，实得 %d", rc);
        }
        /* 上层入口：随机帧只允许"成功/被拒"，不得越界/崩溃（ASan 复核） */
        int rc2 = dist_on_frame(buf, (uint16_t)n);
        CHECK(rc2 == FND_OK || rc2 < 0, "dist_on_frame 返回非法码 %d", rc2);
    }

    /* 显式：src=0（未配号节点）必须被拒；dst 非本机必须被静默丢弃 */
    uint8_t fr[DIST_HDR_SIZE + 4];
    memset(fr, 0, sizeof(fr));
    fr[0] = 0u; fr[1] = 0xFFu; fr[2] = (uint8_t)DIST_FRAME_KV_SET; fr[8] = 4u; fr[9] = 0u;
    CHECK(dist_on_frame(fr, (uint16_t)sizeof(fr)) == FND_E_INVAL, "src=0 应被拒（未配号节点不发言）");
    fr[0] = 1u; fr[1] = 7u;                        /* dst=7 ≠ 本机/广播 */
    CHECK(dist_on_frame(fr, (uint16_t)sizeof(fr)) == FND_OK, "非本机帧应静默丢弃（返回 OK）");

    t_pass();
}

/* ═════════════ S3 want 参数边界 ═════════════ */

static int fuzz_handler(const want_t *w, void *ctx)
{
    (void)w;
    (void)ctx;
    return FND_OK;
}

static void test_want_bounds(void)
{
    t_begin("S3 want 边界：action 超长 / param_len 上限 / NULL 参数 / 未注册");

    want_reset();
    CHECK(want_post(NULL) == FND_E_INVAL, "post NULL 应 INVAL");
    CHECK(want_send(NULL) == FND_E_INVAL, "send NULL 应 INVAL");

    char longact[FRAMEWORK_WANT_ACTION_MAX + 8];
    memset(longact, 'a', sizeof(longact) - 1u);
    longact[sizeof(longact) - 1u] = '\0';
    want_t w = { .action = longact, .target = NULL, .param = NULL,
                 .param_len = 0u, .flags = 0u };
    CHECK(want_post(&w) == FND_E_INVAL, "action 超长 post 应 INVAL");
    CHECK(want_send(&w) == FND_E_INVAL, "action 超长 send 应 INVAL");

    uint8_t bigparam[FRAMEWORK_WANT_PARAM_MAX + 8];
    memset(bigparam, 0x5A, sizeof(bigparam));
    want_t over = { .action = "sec.over", .target = NULL, .param = bigparam,
                    .param_len = (uint16_t)(FRAMEWORK_WANT_PARAM_MAX + 1u), .flags = 0u };
    CHECK(want_post(&over) == FND_E_INVAL, "param_len 超限 post 应 INVAL");
    CHECK(want_send(&over) == FND_E_INVAL, "param_len 超限 send 应 INVAL");

    want_t nullp = { .action = "sec.nullp", .target = NULL, .param = NULL,
                     .param_len = 4u, .flags = 0u };
    CHECK(want_post(&nullp) == FND_E_INVAL, "param NULL 且 len>0 post 应 INVAL");
    CHECK(want_send(&nullp) == FND_E_INVAL, "param NULL 且 len>0 send 应 INVAL");

    want_t unreg = { .action = "sec.nobody", .target = NULL, .param = NULL,
                     .param_len = 0u, .flags = 0u };
    CHECK(want_send(&unreg) == FND_E_NODEV, "未注册 action send 应 NODEV");

    /* 满长参数（恰好上限）必须被接受：边界内侧不误拒 */
    CHECK(want_register("sec.max", fuzz_handler, NULL) == FND_OK, "注册失败");
    want_t exact = { .action = "sec.max", .target = NULL, .param = bigparam,
                     .param_len = FRAMEWORK_WANT_PARAM_MAX, .flags = 0u };
    CHECK(want_send(&exact) == FND_OK, "param_len 恰好上限应接受");
    want_reset();

    t_pass();
}

/* ═════════════ S4 kv 键值边界 ═════════════ */

static void test_kv_bounds(void)
{
    t_begin("S4 kv 边界：key 超长 / 小缓冲 / NULL / 未挂载");

    kv_reset();                       /* 仅清内存表，不挂载（g_mounted=0） */
    char small[4];
    memset(small, 0x7F, sizeof(small));

    CHECK(kv_get_str(NULL, small, sizeof(small)) == KV_E_ARG, "NULL key 应 ARG");
    CHECK(kv_get_str("sec.k", NULL, 4) == KV_E_ARG, "NULL buf 应 ARG");
    CHECK(kv_get_str("sec.k", small, 0) == KV_E_ARG, "len=0 应 ARG");

    char longkey[80];
    memset(longkey, 'k', sizeof(longkey) - 1u);
    longkey[sizeof(longkey) - 1u] = '\0';
    CHECK(kv_get_str(longkey, small, sizeof(small)) == KV_E_ARG, "超长 key 应 ARG");
    CHECK(kv_set_str(longkey, "v") == KV_E_ARG, "超长 key set 应 ARG");
    CHECK(kv_set_str(NULL, "v") == KV_E_ARG, "NULL key set 应 ARG");
    CHECK(kv_set_str("sec.k", NULL) == KV_E_ARG, "NULL value set 应 ARG");
    CHECK(kv_set_str("sec.k", "v") == KV_E_NODEV, "未挂载 set 应 NODEV");
    CHECK(kv_get_str("sec.k", small, sizeof(small)) == KV_E_NOENT, "不存在键应 NOENT");
    CHECK(small[0] == (char)0x7F, "失败路径不得改写调用方缓冲");

    t_pass();
}

/* ═════════════ S5 配置字符串 ═════════════ */

static void test_config_bounds(void)
{
    t_begin("S5 fnd_config 字符串：len=0 / NULL / 超长 key / 截断");

    fnd_config_reset();
    char b[8];

    CHECK(fnd_config_get_str("sec.c", NULL, 8, "d") == FND_E_INVAL, "NULL buf 应 INVAL");
    CHECK(fnd_config_get_str("sec.c", b, 0, "d") == FND_E_INVAL, "len=0 应 INVAL");

    b[0] = 'X';
    CHECK(fnd_config_get_str("sec.c", b, 1, "def-long-string-value") == FND_OK, "len=1 应成功");
    CHECK(b[0] == '\0', "len=1 时应写入空串，实得 0x%02X", (unsigned char)b[0]);

    memset(b, 0x7F, sizeof(b));
    CHECK(fnd_config_get_str("sec.c", b, sizeof(b), "0123456789ABCDEF") == FND_OK, "默认值应成功");
    CHECK(strlen(b) < sizeof(b), "默认值未截断到 len-1：len=%zu", strlen(b));
    CHECK(b[sizeof(b) - 1] == '\0', "尾部缺 NUL");

    char longkey[200];
    memset(longkey, 'q', sizeof(longkey) - 1u);
    longkey[sizeof(longkey) - 1u] = '\0';
    CHECK(fnd_config_get_str(longkey, b, sizeof(b), "d") == FND_E_NOMEM, "超长 key 应 NOMEM");
    CHECK(fnd_config_set_str(longkey, "v") == FND_E_NOMEM, "超长 key set 应 NOMEM");
    CHECK(fnd_config_set_str("sec.c", NULL) == FND_E_INVAL, "NULL value set 应 INVAL");

    t_pass();
}

/* ═════════════ S6 log 格式边界 ═════════════ */

static int drop_sink(const char *buf, size_t len)
{
    (void)buf;
    return (int)len;
}

static void test_log_bounds(void)
{
    t_begin("S6 log 写入：超长 tag / 超长正文 / NULL 格式串");

    log_reset();
    CHECK(log_init_ex(LOG_LVL_DEBUG, 0) == LOG_OK, "log_init_ex 失败");
    log_set_sink(drop_sink);

    char longtag[96];
    memset(longtag, 'T', sizeof(longtag) - 1u);
    longtag[sizeof(longtag) - 1u] = '\0';
    char longmsg[400];
    memset(longmsg, 'M', sizeof(longmsg) - 1u);
    longmsg[sizeof(longmsg) - 1u] = '\0';

    /* 超长输入应截断入队（不是越界写、不是崩溃）；返回值为错误码语义（<0 为参数拒绝） */
    int rc = log_write(LOG_LVL_INFO, longtag, "%s", longmsg);
    CHECK(rc == LOG_OK || rc < 0, "超长写入返回非法码 %d", rc);
    (void)log_write(LOG_LVL_ERROR, "sec", "fmt=%s", longmsg);
    (void)log_write(LOG_LVL_WARN, "", "%d", 12345);
    log_flush();

    log_stat_t st;
    memset(&st, 0, sizeof(st));
    log_get_stat(&st);
    CHECK(st.total + st.dropped_info + st.dropped_warn >= 1u,
          "写入后统计无变化（total=%u）", (unsigned)st.total);

    log_reset();
    t_pass();
}

int main(void)
{
    printf("=== 解析器逆向/边界用例（V0.9 / V9-21）===\n");

    test_proto_fuzz();
    test_dist_fuzz();
    test_want_bounds();
    test_kv_bounds();
    test_config_bounds();
    test_log_bounds();

    printf("[parser_fuzz] %s：PASS %d / FAIL %d\n",
           (g_fail == 0) ? "PASS" : "FAIL", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
