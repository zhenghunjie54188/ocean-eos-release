/*
 * test_dist_link.c —— 帧流层（V7-6 的协议部分）
 *
 * 为什么这份用例必须有，而 run_two_node.sh 不能替代它：
 *   两节点仿真跑一次要好几分钟，还依赖 Renode + 两份 ARM 构建。
 *   而"粘包 / 断包 / 噪声前缀 / CRC 错"这四类故障在正常链路上几乎不出现，
 *   却恰恰是字节流层最容易写错的地方 —— 靠仿真去撞它们，成本高且不稳定。
 *   所以分帧逻辑单独用 host 单测按确定的方式打一遍。
 *
 * 覆盖：
 *   L1 打包往返           L5 噪声前缀后重新同步
 *   L2 一次喂完整帧       L6 CRC 错被丢弃
 *   L3 粘包（两帧连发）   L7 长度非法被丢弃
 *   L4 逐字节喂（断包）   L8 端到端：封帧 → 喂回 → KV 真的被更新
 *   L9 半帧超时强制复位   L10 链路 up/down 判定
 */

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "fnd_err.h"
#include "dist.h"
#include "dist_link.h"

static int g_pass;
static int g_fail;

#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("  FAIL "); printf(__VA_ARGS__); printf("\n"); g_fail++; return; } } while (0)
#define PASS(msg) do { printf("  ok   %s\n", msg); g_pass++; } while (0)

/* ── 出口桩：把发出去的字节攒起来，供用例直接喂回去 ── */
static uint8_t  g_wire[DIST_LINK_FRAME_MAX * 4];
static uint16_t g_wire_len;

static int stub_out(const uint8_t *buf, uint16_t len)
{
    if ((uint32_t)g_wire_len + len > sizeof(g_wire)) return FND_E_NOMEM;
    memcpy(&g_wire[g_wire_len], buf, len);
    g_wire_len = (uint16_t)(g_wire_len + len);
    return FND_OK;
}

static void wire_clear(void) { g_wire_len = 0u; }

/* ── L1 打包往返 ── */
static void test_pack(void)
{
    const uint8_t payload[] = { 0x11, 0x22, 0x33 };
    uint8_t buf[32];

    int n = dist_link_pack(payload, (uint16_t)sizeof(payload), buf, (uint16_t)sizeof(buf));
    CHECK(n == (int)(sizeof(payload) + DIST_LINK_OVERHEAD), "封包长度不对：%d", n);
    CHECK(buf[0] == DIST_LINK_SOF, "缺 SOF");
    CHECK(buf[1] == 3u && buf[2] == 0u, "长度字段不对");

    /* cap 不足必须明确失败，不能截断后"看起来成功" */
    CHECK(dist_link_pack(payload, 3u, buf, 4u) == FND_E_NOMEM, "cap 不足应返回 NOMEM");
    CHECK(dist_link_pack(payload, DIST_LINK_PAYLOAD_MAX + 1u, buf,
                         (uint16_t)sizeof(buf)) == FND_E_INVAL, "超长载荷应被拒");
    PASS("封包格式与边界");
}

/* ── L2 一次喂完整帧 ── */
static void test_one_shot(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);

    /* 造一个最小可用的 dist 帧（PING，无载荷） */
    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;
    f.hdr.len      = 0u;

    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    CHECK(fn > 0, "dist 序列化失败");

    CHECK(dist_link_send(frame, (uint16_t)fn) == FND_OK, "链路发送失败");
    CHECK(g_wire_len > 0u, "出口没收到字节");

    uint16_t done = dist_link_feed(g_wire, g_wire_len);
    CHECK(done == 1u, "应还原 1 帧，实为 %u", (unsigned)done);
    CHECK(dist_link_rx_frames() == 1u, "rx_frames 计数不对");
    CHECK(dist_link_rx_dropped() == 0u, "不该有丢弃");
    PASS("一次喂入完整帧");
}

/* ── L3 粘包：两帧连在一起 ── */
static void test_sticky(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;

    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));

    (void)dist_link_send(frame, (uint16_t)fn);
    (void)dist_link_send(frame, (uint16_t)fn);
    CHECK(g_wire_len > 0u, "出口没收到字节");

    uint16_t done = dist_link_feed(g_wire, g_wire_len);
    CHECK(done == 2u, "粘包应还原 2 帧，实为 %u", (unsigned)done);
    PASS("粘包（两帧连发）");
}

/* ── L4 断包：逐字节喂 ── */
static void test_fragmented(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;

    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    (void)dist_link_send(frame, (uint16_t)fn);

    uint16_t total = 0u;
    for (uint16_t i = 0; i < g_wire_len; i++) {
        uint8_t one = g_wire[i];
        total = (uint16_t)(total + dist_link_feed(&one, 1u));
    }
    CHECK(total == 1u, "逐字节喂应还原 1 帧，实为 %u", (unsigned)total);
    PASS("断包（逐字节喂）");
}

/* ── L5 噪声前缀：先来一堆垃圾字节，之后必须能重新同步 ── */
static void test_noise(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;

    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    (void)dist_link_send(frame, (uint16_t)fn);

    const uint8_t junk[] = { 0x00, 0xAA, 0x55, 0x13, 0x37 };
    uint8_t mixed[sizeof(junk) + DIST_LINK_FRAME_MAX];
    memcpy(mixed, junk, sizeof(junk));
    memcpy(&mixed[sizeof(junk)], g_wire, g_wire_len);

    uint16_t done = dist_link_feed(mixed, (uint16_t)(sizeof(junk) + g_wire_len));
    CHECK(done == 1u, "噪声之后应能重新同步出 1 帧，实为 %u", (unsigned)done);
    PASS("噪声前缀后重新同步");
}

/* ── L6 CRC 错必须丢 ── */
static void test_bad_crc(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;

    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    (void)dist_link_send(frame, (uint16_t)fn);

    g_wire[g_wire_len - 1u] ^= 0xFFu;      /* 破坏 CRC */

    uint16_t done = dist_link_feed(g_wire, g_wire_len);
    CHECK(done == 0u, "CRC 错不该还原出帧");
    CHECK(dist_link_rx_dropped() >= 1u, "CRC 错应计入 dropped");
    PASS("CRC 错被丢弃");
}

/* ── L7 长度非法（> 上限）必须丢弃且不死锁 ── */
static void test_bad_len(void)
{
    dist_link_reset();
    const uint8_t bad[] = { DIST_LINK_SOF, 0xFFu, 0xFFu, 0x00 };
    (void)dist_link_feed(bad, (uint16_t)sizeof(bad));
    CHECK(dist_link_rx_dropped() >= 1u, "超长声明应计入 dropped");

    /* 之后仍能正常收帧：状态机必须回到 WAIT_SOF，不能卡在 LS_PAYLOAD */
    wire_clear();
    (void)dist_link_set_out(stub_out);
    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;
    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    (void)dist_link_send(frame, (uint16_t)fn);
    CHECK(dist_link_feed(g_wire, g_wire_len) == 1u, "长度非法之后应能继续收帧");
    PASS("长度非法被丢弃且状态机复位");
}

/* ── L9 半帧超时必须强制复位 ──
 *
 * 没有这条超时的时候，状态机会永久停在 LS_PAYLOAD 等那几十个字节：
 * 此后每一个到达的字节都被当成"上一帧的载荷"吃进缓冲。表现出来是
 * "链路看着在收数据，但再也解析不出帧"，而计数上 rx 不涨、drop 也不涨 ——
 * 最难查的那一类。 */
static void test_partial_timeout(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);

    /* 只喂帧头：SOF + 声明 20 字节，然后停住（模拟对端掉电/线被拔） */
    const uint8_t head[] = { DIST_LINK_SOF, 20u, 0u };
    (void)dist_link_feed(head, (uint16_t)sizeof(head));

    dist_link_tick(1000u);                       /* 起始时刻 */
    dist_link_tick(1050u);                       /* 50 ms，未超限 */
    CHECK(dist_link_partial_timeouts() == 0u, "未超时不该复位");

    dist_link_tick(1200u);                       /* 200 ms，超限 */
    CHECK(dist_link_partial_timeouts() == 1u,
          "超时应复位一次，实为 %u", (unsigned)dist_link_partial_timeouts());
    CHECK(dist_link_rx_dropped() >= 1u, "半帧丢弃应计入 dropped");

    /* 复位之后下一帧必须还能收 —— 这才是超时存在的意义 */
    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;
    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    wire_clear();
    (void)dist_link_send(frame, (uint16_t)fn);
    CHECK(dist_link_feed(g_wire, g_wire_len) == 1u, "超时复位后应能继续收帧");
    PASS("半帧超时复位且能继续收帧");
}

/* ── L10 链路 up/down 判定 ── */
static void test_link_up(void)
{
    dist_link_reset();
    CHECK(dist_link_up(1000u) == 0, "从没收到过帧不该判 up");

    wire_clear();
    (void)dist_link_set_out(stub_out);
    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1u;
    f.hdr.type     = DIST_FRAME_TRIGGER;
    uint8_t frame[16];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    (void)dist_link_send(frame, (uint16_t)fn);
    (void)dist_link_feed(g_wire, g_wire_len);

    dist_link_tick(2000u);                       /* 记下最后收帧时刻 */
    CHECK(dist_link_up(2500u) == 1, "3 s 内应判 up");
    CHECK(dist_link_up(2000u + DIST_LINK_RX_TIMEOUT_MS) == 1, "刚好到边界应仍为 up");
    CHECK(dist_link_up(2000u + DIST_LINK_RX_TIMEOUT_MS + 1u) == 0, "超时后应判 down");
    PASS("链路 up/down 判定");
}

/* ── L8 端到端：封帧 → 喂回 → 真正改到 KV ── */
static void test_end_to_end(void)
{
    dist_link_reset();
    wire_clear();
    (void)dist_link_set_out(stub_out);
    (void)dist_set_link(NULL);              /* 关掉回环，避免自己收自己 */

    /* 对端（node=2）写一条 KV，走完整链路：封包 → 字节流 → 解包 → dist_on_frame */
    uint8_t payload[DIST_KEY_MAX + 4u];
    memset(payload, 0, sizeof(payload));
    memcpy(payload, "e2e", 4);
    payload[DIST_KEY_MAX] = 0x2A;           /* 值 = 42 */

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 2u;
    /* dst 必须是**本机节点号**：dist_on_frame 会过滤掉"不是给我也不是广播"的帧，
     * 写 DIST_NODE_LOCAL(0) 在本机 node=1 时会被正确丢弃 —— 这正是过滤该有的行为。 */
    f.hdr.dst_node = dist_node_id();
    f.hdr.type     = DIST_FRAME_KV_SET;
    f.hdr.seq      = 77u;
    f.hdr.len      = (uint16_t)sizeof(payload);
    memcpy(f.payload, payload, sizeof(payload));

    uint8_t frame[32];
    int fn = dist_serialize(&f, frame, (uint16_t)sizeof(frame));
    CHECK(fn > 0, "dist 序列化失败");

    CHECK(dist_link_send(frame, (uint16_t)fn) == FND_OK, "链路发送失败");
    /* 中间插一段垃圾，模拟真实链路的噪声。
     * 注意这里**不能**放 0x7E：那会让接收侧误认为新帧起点，接着把帧头字节当成
     * 长度去解，结果是长度非法 → 丢弃 → 从下一字节重新找 SOF，而这一帧已经没有
     * 第二个 SOF 了，整帧就丢了。这是分帧层的真实局限（SOF 不转义），
     * 所以噪声用例只用非 SOF 的垃圾字节，另外用 CRC 错覆盖"误同步"那一条。 */
    const uint8_t junk[] = { 0x00, 0xAA };
    uint8_t stream[sizeof(junk) + DIST_LINK_FRAME_MAX];
    memcpy(stream, junk, sizeof(junk));
    memcpy(&stream[sizeof(junk)], g_wire, g_wire_len);
    CHECK(dist_link_feed(stream, (uint16_t)(sizeof(junk) + g_wire_len)) == 1u,
          "端到端应还原 1 帧");

    uint32_t v = 0u;
    CHECK(dist_kv_get("e2e", &v) == FND_OK && v == 42u,
          "KV 未按预期更新，实为 %u", (unsigned)v);
    PASS("端到端：字节流 → KV 更新");
}

int main(void)
{
    printf("══ dist_link 用例 ══\n");

    (void)dist_set_node_id(1u);

    test_pack();
    test_one_shot();
    test_sticky();
    test_fragmented();
    test_noise();
    test_bad_crc();
    test_bad_len();
    test_partial_timeout();
    test_link_up();
    test_end_to_end();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
