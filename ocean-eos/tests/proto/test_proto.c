/*
 * test_proto.c —— proto 组件验证（S3 首批）
 *
 * 重点不在"正常帧能编能解"，而在**异常输入如何收敛**：
 * 拆包、粘包、垃圾前导、CRC 错、长度越界。
 * 现场 90% 的"解析不出来"都出在这几种情况，而不是算法。
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "proto.h"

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

/* ═════════════ T1 CRC 标准值 ═════════════ */

static void test_crc_vectors(void)
{
    t_begin("T1 CRC 标准检查值");

    const char *s = "123456789";

    /* 这两个值是 CRC 界的通用自检向量，写错多项式/方向/初值都会对不上 */
    CHECK(proto_crc16_ccitt(s, 9) == 0x29B1u,
          "CRC16/CCITT-FALSE 得 0x%04X，期望 0x29B1", proto_crc16_ccitt(s, 9));
    CHECK(proto_crc32(s, 9) == 0xCBF43926u,
          "CRC32 得 0x%08X，期望 0xCBF43926", proto_crc32(s, 9));

    /* 空输入：CRC16 返回初值 0xFFFF，CRC32 返回 0 */
    CHECK(proto_crc16_ccitt(NULL, 0) == 0xFFFFu, "空输入 CRC16 应为初值 0xFFFF");
    CHECK(proto_crc32(NULL, 0) == 0u, "空输入 CRC32 应为 0");

    /* 单字节改动必须改变校验值（防"常数化"实现） */
    uint8_t a = 0x00, b = 0x01;
    CHECK(proto_crc16_ccitt(&a, 1) != proto_crc16_ccitt(&b, 1), "不同输入得到相同 CRC16");

    t_pass();
}

/* ═════════════ T2 编码布局 ═════════════ */

static void test_encode_layout(void)
{
    t_begin("T2 编码布局与容量检查");

    uint8_t buf[64];
    proto_frame_t f = { .len = 3 };
    f.payload[0] = 0x11; f.payload[1] = 0x22; f.payload[2] = 0x33;

    size_t n = proto_frame_encode(&f, buf, sizeof(buf));
    CHECK(n == PROTO_FRAME_OVERHEAD + 3u, "编码长度应为 %u，实得 %u",
          (unsigned)(PROTO_FRAME_OVERHEAD + 3u), (unsigned)n);

    CHECK(buf[0] == 0xAA && buf[1] == 0x55, "帧头错：%02X %02X", buf[0], buf[1]);
    CHECK(buf[2] == 3 && buf[3] == 0, "长度字段应小端 03 00，实得 %02X %02X", buf[2], buf[3]);
    CHECK(buf[4] == 0x11 && buf[6] == 0x33, "负载错位");

    uint16_t crc = proto_crc16_ccitt(f.payload, 3);
    CHECK(buf[7] == (uint8_t)(crc & 0xFF) && buf[8] == (uint8_t)(crc >> 8),
          "CRC 字段未按小端写入");

    /* 容量不足必须返回 0，不能写越界 */
    uint8_t small[PROTO_FRAME_OVERHEAD + 2u];
    CHECK(proto_frame_encode(&f, small, sizeof(small)) == 0, "容量不足却编码成功");

    /* 负载超上限必须拒绝 */
    proto_frame_t big = { .len = (uint16_t)(PROTO_FRAME_MAX_PAYLOAD + 1u) };
    CHECK(proto_frame_encode(&big, buf, sizeof(buf)) == 0, "超长负载未被拒绝");

    t_pass();
}

/* ═════════════ T3 往返 ═════════════ */

static void test_roundtrip(void)
{
    t_begin("T3 编解码往返");

    uint8_t buf[256];

    for (uint16_t len = 0; len <= PROTO_FRAME_MAX_PAYLOAD; len += 7) {
        proto_frame_t in = { .len = len };
        for (uint16_t i = 0; i < len; i++) in.payload[i] = (uint8_t)(i * 37u + 11u);

        size_t n = proto_frame_encode(&in, buf, sizeof(buf));
        CHECK(n > 0, "len=%u 编码失败", len);

        proto_frame_t out;
        size_t used = 0;
        int rc = proto_frame_decode(buf, n, &out, &used);
        CHECK(rc == PROTO_OK, "len=%u 解码失败 rc=%d", len, rc);
        CHECK(used == n, "len=%u 消费长度 %u != 帧长 %u",
              len, (unsigned)used, (unsigned)n);
        CHECK(out.len == len, "len 不一致");
        CHECK(memcmp(out.payload, in.payload, len) == 0, "负载不一致（len=%u）", len);
    }

    t_pass();
}

/* ═════════════ T4 拆包（逐字节喂）═════════════ */

static void test_streaming_split(void)
{
    t_begin("T4 拆包：逐字节喂入");

    proto_frame_t in = { .len = 5 };
    for (uint16_t i = 0; i < 5; i++) in.payload[i] = (uint8_t)(0xA0u + i);

    uint8_t frame[64];
    size_t n = proto_frame_encode(&in, frame, sizeof(frame));
    CHECK(n > 0, "编码失败");

    uint8_t acc[64];
    size_t acc_len = 0;
    int done = 0;

    for (size_t i = 0; i < n; i++) {
        acc[acc_len++] = frame[i];

        proto_frame_t out;
        size_t used = 0;
        int rc = proto_frame_decode(acc, acc_len, &out, &used);

        if (i + 1u < n) {
            CHECK(rc == PROTO_E_AGAIN, "第 %u 字节就解出帧了（半帧应返回 AGAIN）",
                  (unsigned)(i + 1u));
        } else {
            CHECK(rc == PROTO_OK, "整帧到齐仍失败 rc=%d", rc);
            CHECK(memcmp(out.payload, in.payload, 5) == 0, "负载不一致");
            done = 1;
        }
    }
    CHECK(done == 1, "未完成解析");

    t_pass();
}

/* ═════════════ T5 粘包（两帧连发）═════════════ */

static void test_sticky_packets(void)
{
    t_begin("T5 粘包：一次喂入两帧");

    proto_frame_t a = { .len = 2 }, b = { .len = 4 };
    a.payload[0] = 'A'; a.payload[1] = 'a';
    for (int i = 0; i < 4; i++) b.payload[i] = (uint8_t)('0' + i);

    uint8_t buf[128];
    size_t na = proto_frame_encode(&a, buf, sizeof(buf));
    size_t nb = proto_frame_encode(&b, buf + na, sizeof(buf) - na);
    CHECK(na > 0 && nb > 0, "编码失败");

    proto_frame_t out;
    size_t used = 0;

    int rc = proto_frame_decode(buf, na + nb, &out, &used);
    CHECK(rc == PROTO_OK, "第一帧解码失败 rc=%d", rc);
    CHECK(used == na, "第一帧消费长度应为 %u，实得 %u", (unsigned)na, (unsigned)used);
    CHECK(out.len == 2 && out.payload[0] == 'A', "第一帧内容错");

    /* 调用方按 used 推进后，第二帧必须能解出来 */
    rc = proto_frame_decode(buf + used, na + nb - used, &out, &used);
    CHECK(rc == PROTO_OK, "第二帧解码失败 rc=%d", rc);
    CHECK(out.len == 4 && out.payload[3] == '3', "第二帧内容错");

    t_pass();
}

/* ═════════════ T6 垃圾前导 ═════════════ */

static void test_garbage_prefix(void)
{
    t_begin("T6 垃圾前导：丢弃到帧头");

    uint8_t buf[64];
    proto_frame_t f = { .len = 1 };
    f.payload[0] = 0x5A;

    buf[0] = 0x00; buf[1] = 0xFF; buf[2] = 0x12;      /* 3 字节垃圾 */
    size_t n = proto_frame_encode(&f, buf + 3, sizeof(buf) - 3);
    CHECK(n > 0, "编码失败");

    proto_frame_t out;
    size_t used = 0;

    /* 第一次：告诉调用方丢 3 字节 */
    int rc = proto_frame_decode(buf, 3u + n, &out, &used);
    CHECK(rc == PROTO_E_AGAIN, "有垃圾前导时应返回 AGAIN，实得 %d", rc);
    CHECK(used == 3u, "应消费 3 字节垃圾，实得 %u", (unsigned)used);

    /* 第二次：干净帧 */
    rc = proto_frame_decode(buf + used, 3u + n - used, &out, &used);
    CHECK(rc == PROTO_OK, "去掉垃圾后应解出帧，rc=%d", rc);
    CHECK(out.len == 1 && out.payload[0] == 0x5A, "内容错");

    t_pass();
}

/* ═════════════ T7 CRC 错与重新同步 ═════════════ */

static void test_bad_crc_resync(void)
{
    t_begin("T7 CRC 错：重同步到下一帧");

    uint8_t buf[128];
    proto_frame_t bad = { .len = 3 };
    bad.payload[0] = 1; bad.payload[1] = 2; bad.payload[2] = 3;
    size_t nb = proto_frame_encode(&bad, buf, sizeof(buf));
    CHECK(nb > 0, "编码失败");

    buf[4] ^= 0xFF;                        /* 篡改一个负载字节，保持长度不变 */

    proto_frame_t good = { .len = 2 };
    good.payload[0] = 0xDE; good.payload[1] = 0xAD;
    size_t ng = proto_frame_encode(&good, buf + nb, sizeof(buf) - nb);
    CHECK(ng > 0, "编码第二帧失败");

    proto_frame_t out;
    size_t used = 0;

    int rc = proto_frame_decode(buf, nb + ng, &out, &used);
    CHECK(rc == PROTO_E_CRC, "篡改后应返回 PROTO_E_CRC，实得 %d", rc);
    CHECK(used == 2u, "应只跳过一个帧头（2 字节），实得 %u", (unsigned)used);

    /* 关键：跳过 2 字节后，坏帧剩余部分当垃圾丢掉，最终必须能解出第二帧。
       这里模拟调用方的真实循环。 */
    size_t off = used;
    int found = 0;
    for (int guard = 0; guard < 64 && off < nb + ng; guard++) {
        rc = proto_frame_decode(buf + off, nb + ng - off, &out, &used);
        if (rc == PROTO_OK) { found = 1; break; }
        if (used == 0) break;
        off += used;
    }
    CHECK(found == 1, "CRC 错之后未能重新同步到下一帧");
    CHECK(out.len == 2 && out.payload[0] == 0xDE, "重同步后拿到的不是第二帧");

    t_pass();
}

/* ═════════════ T8 长度越界 ═════════════ */

static void test_bad_length(void)
{
    t_begin("T8 长度越界：跳过帧头");

    uint8_t buf[16] = { 0xAA, 0x55, 0xFF, 0x7F, 0, 0, 0, 0 };   /* 长度 0x7FFF */
    proto_frame_t out;
    size_t used = 0;

    int rc = proto_frame_decode(buf, sizeof(buf), &out, &used);
    CHECK(rc == PROTO_E_LEN, "超长长度应返回 PROTO_E_LEN，实得 %d", rc);
    CHECK(used == 2u, "应跳过 2 字节帧头，实得 %u", (unsigned)used);

    /* 参数检查 */
    CHECK(proto_frame_decode(NULL, 0, &out, &used) == PROTO_E_ARG, "NULL 输入未拒绝");
    CHECK(proto_frame_decode(buf, sizeof(buf), NULL, &used) == PROTO_E_ARG, "NULL 输出未拒绝");

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== proto 组件验证 ===\n");
    printf("PROTO_FRAME_MAX_PAYLOAD = %u, 帧开销 = %u\n\n",
           (unsigned)PROTO_FRAME_MAX_PAYLOAD, (unsigned)PROTO_FRAME_OVERHEAD);

    test_crc_vectors();
    test_encode_layout();
    test_roundtrip();
    test_streaming_split();
    test_sticky_packets();
    test_garbage_prefix();
    test_bad_crc_resync();
    test_bad_length();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
