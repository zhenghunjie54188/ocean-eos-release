/*
 * test_dist.c —— 分布式子系统（V0.7 V7-6）
 *
 * 没有第二个节点的情况下怎么验：
 *   把"链路"换成回环函数 —— 发送时直接把字节喂回 dist_on_frame。
 *   这验证的是**帧编解码 + LWW + 触发派发**这三件真实逻辑，
 *   不验证 UART/ETH 的物理链路（那是环境问题，不是代码问题）。
 *
 * 覆盖：
 *   D1 序列化往返          D5 LWW 覆盖规则
 *   D2 未注入链路时失败    D5b Lamport：收帧后本地写入不回退
 *   D3 KV 本地读写         D6 触发注册与派发
 *   D4 on_frame 更新 KV    D7 重复注册 / 容量
 */

#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "eos_subsys.h"
#include "fnd_err.h"
#include "dist.h"
#if EOS_SUB_RUNTIME
#include "fnd_config.h"
#endif

static int g_pass;
static int g_fail;

#define CHECK(cond, ...) do { if (!(cond)) { \
    printf("  FAIL "); printf(__VA_ARGS__); printf("\n"); g_fail++; return; } } while (0)
#define PASS(msg) do { printf("  ok   %s\n", msg); g_pass++; } while (0)

/* ── 回环链路：发送即回灌，模拟"对端立刻收到" ── */
static int loop_link(const uint8_t *buf, uint16_t len)
{
    return dist_on_frame(buf, len);
}

/* ── D1 序列化往返 ── */
static void test_serialize(void)
{
    dist_frame_t f, back;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 1;
    f.hdr.dst_node = 2;
    f.hdr.type     = DIST_FRAME_TRIGGER;
    f.hdr.seq      = 0x1234;
    f.hdr.len      = 3;
    f.payload[0] = 'a'; f.payload[1] = 'b'; f.payload[2] = 'c';

    uint8_t buf[24];
    int n = dist_serialize(&f, buf, (uint16_t)sizeof(buf));
    /* 不写死 11：帧头长度是线格式契约，改一次位宽这条就会假红/假绿。
     * 期望值 = 帧头 + 载荷 3 字节。 */
    CHECK(n == (int)(DIST_HDR_SIZE + 3u),
          "序列化长度应为 %d（帧头 %u + 载荷 3），实为 %d",
          (int)(DIST_HDR_SIZE + 3u), (unsigned)DIST_HDR_SIZE, n);

    CHECK(dist_deserialize(buf, (uint16_t)n, &back) == FND_OK, "反序列化失败");
    CHECK(back.hdr.seq == 0x1234, "seq 不一致");
    CHECK(back.hdr.len == 3, "len 不一致");
    CHECK(memcmp(back.payload, "abc", 3) == 0, "载荷不一致");
    PASS("序列化往返");
}

/* ── D2 未注入链路时明确失败 ── */
static void test_no_link(void)
{
    (void)dist_set_link(NULL);
    CHECK(dist_link_ready() == 0, "不该有链路");
    CHECK(dist_kv_sync(1) == FND_E_STATE, "无链路时 sync 应返回 E_STATE");
    CHECK(dist_sched_trigger(1, 7, NULL, 0) == FND_E_STATE, "无链路时 trigger 应返回 E_STATE");

    /* 本地写入仍然成功 —— 只是不广播 */
    CHECK(dist_kv_set("no_link", 42) == FND_OK, "无链路的本地写应成功");
    uint32_t v = 0;
    CHECK(dist_kv_get("no_link", &v) == FND_OK && v == 42, "本地读应成功");
    PASS("未注入链路时失败/本地可写");
}

/* ── D3 + D4 KV 读写与收帧更新 ── */
static void test_kv(void)
{
    (void)dist_set_link(loop_link);

    CHECK(dist_kv_set("k1", 100) == FND_OK, "写失败");
    uint32_t v = 0;
    CHECK(dist_kv_get("k1", &v) == FND_OK && v == 100, "读回值不对");

    CHECK(dist_kv_get("nope", &v) == FND_E_NODEV, "不存在的 key 应返回 NODEV");

    /* 构造一帧更大的 seq，on_frame 应覆盖 */
    uint8_t buf[DIST_KEY_MAX + 4u];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "k1", 3);
    buf[DIST_KEY_MAX]      = 200;
    buf[DIST_KEY_MAX + 1u] = 0;
    buf[DIST_KEY_MAX + 2u] = 0;
    buf[DIST_KEY_MAX + 3u] = 0;

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 2;
    f.hdr.dst_node = dist_node_id();   /* 发给本机：跟随实际节点号，不能写死 0 */
    f.hdr.type     = DIST_FRAME_KV_SET;
    f.hdr.seq      = 60000u;   /* 远大于本地 seq */
    f.hdr.len      = (uint16_t)sizeof(buf);
    memcpy(f.payload, buf, sizeof(buf));

    uint8_t wire[DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    int n = dist_serialize(&f, wire, (uint16_t)sizeof(wire));
    CHECK(n > 0, "序列化失败");
    CHECK(dist_on_frame(wire, (uint16_t)n) == FND_OK, "收帧失败");
    CHECK(dist_kv_get("k1", &v) == FND_OK && v == 200, "更大 seq 应覆盖，实为 %u", (unsigned)v);
    PASS("KV 读写 + 收帧更新");
}

/* ── D5 LWW：更小的 seq 不覆盖 ── */
static void test_lww(void)
{
    CHECK(dist_kv_set("lww", 7) == FND_OK, "写失败");

    uint8_t buf[DIST_KEY_MAX + 4u];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "lww", 3);
    buf[DIST_KEY_MAX] = 99;      /* 旧值 */

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 2;
    f.hdr.dst_node = dist_node_id();   /* 发给本机（见 D6 的说明：别写死 0） */
    f.hdr.type     = DIST_FRAME_KV_SET;
    f.hdr.seq      = 1;          /* 远小于本地 seq */
    f.hdr.len      = (uint16_t)sizeof(buf);
    memcpy(f.payload, buf, sizeof(buf));

    uint8_t wire[DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    int n = dist_serialize(&f, wire, (uint16_t)sizeof(wire));
    CHECK(dist_on_frame(wire, (uint16_t)n) == FND_OK, "收帧失败");

    uint32_t v = 0;
    CHECK(dist_kv_get("lww", &v) == FND_OK && v == 7, "旧 seq 不该覆盖，实为 %u", (unsigned)v);
    PASS("LWW 拒绝更旧的序号");
}

/* ── D5b Lamport：收到远端高时间戳后，本地写入必须还能赢回来 ──
 *
 * 这条用例是旧实现的回归锁：以前 seq 是两个节点各自从 1 自增的计数器，
 * 本地时钟从不被远端抬高，于是 B 收到 A 的 61000 之后再写，新值的 seq 只有个位数，
 * 永远被判"更旧"而丢弃 —— B 的这条 key 从此再也改不动。
 * 单节点回环测不出，两节点一跑就错。 */
static void test_lamport(void)
{
    (void)dist_set_link(loop_link);
    uint32_t v = 0;

    CHECK(dist_kv_set("lam", 1) == FND_OK, "本地写失败");

    /* 模拟对端（node=2）用远大的时间戳写同一个 key */
    uint8_t buf[DIST_KEY_MAX + 4u];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "lam", 4);
    buf[DIST_KEY_MAX] = 2;                 /* 值 = 2 */

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 2;
    f.hdr.dst_node = dist_node_id();   /* 发给本机（见 D6 的说明：别写死 0） */
    f.hdr.type     = DIST_FRAME_KV_SET;
    f.hdr.seq      = 61000u;
    f.hdr.len      = (uint16_t)sizeof(buf);
    memcpy(f.payload, buf, sizeof(buf));

    uint8_t wire[DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    int n = dist_serialize(&f, wire, (uint16_t)sizeof(wire));
    CHECK(n > 0, "序列化失败");
    CHECK(dist_on_frame(wire, (uint16_t)n) == FND_OK, "收帧失败");
    CHECK(dist_kv_get("lam", &v) == FND_OK && v == 2, "对端值应生效，实为 %u", (unsigned)v);

    /* 关键断言：本地时钟已被抬到 61000，这次写入必须大于它 */
    CHECK(dist_kv_set("lam", 3) == FND_OK, "收帧后本地写失败");
    CHECK(dist_kv_get("lam", &v) == FND_OK && v == 3,
          "收帧后本地写入应赢回，实为 %u", (unsigned)v);
    PASS("Lamport：收帧后本地写入不回退");
}

/* ── D6 触发注册与派发 ── */
static int g_trig_calls;
static uint8_t g_trig_from;

static void on_trigger(uint8_t from, const void *arg, uint16_t len)
{
    (void)arg; (void)len;
    g_trig_calls++;
    g_trig_from = from;
}

static void test_trigger(void)
{
    g_trig_calls = 0;

    CHECK(dist_sched_register(9, on_trigger) == FND_OK, "注册失败");
    CHECK(dist_sched_register(9, on_trigger) == FND_E_STATE, "重复注册应被拒");

    /* 通过链路触发自己（回环）。
     *
     * 目的地址必须用 DIST_NODE_LOCAL 还是 BROADCAST，取决于本机节点号：
     *   - main 里已把节点号设成 1（不设的话发出去的帧 src=0，会被 on_frame 的
     *     源地址校验挡掉 —— 那条校验是 2026-12-12 加的，用来挡"没配号的固件"）；
     *   - 此时 dst=DIST_NODE_LOCAL(0) 既不等于本机 1、也不是广播 → 会被目的过滤丢弃。
     * 所以这里发广播，语义上就是"谁收到谁处理"，回环自然命中本机。 */
    CHECK(dist_sched_trigger((uint8_t)DIST_BROADCAST, 9, NULL, 0) == FND_OK, "触发失败");
    CHECK(g_trig_calls == 1, "回调应被调用一次，实为 %d", g_trig_calls);
    PASS("触发注册与派发");

    /* 未注册的 task_id */
    CHECK(dist_sched_trigger((uint8_t)DIST_BROADCAST, 77, NULL, 0) != FND_OK,
          "未注册的 task 应失败");
    PASS("未注册任务被拒");
}

/* ── D7 触发表容量 ── */
static void test_capacity(void)
{
    /* 已经注册了 9，再填满剩下 7 个 */
    for (uint16_t i = 0; i < DIST_TASK_MAX; i++) {
        uint16_t id = (uint16_t)(100u + i);
        int rc = dist_sched_register(id, on_trigger);
        if (rc == FND_E_NOMEM) break;
        CHECK(rc == FND_OK, "第 %u 个注册失败 rc=%d", (unsigned)i, rc);
    }
    CHECK(dist_sched_register(999, on_trigger) == FND_E_NOMEM, "超容量应返回 NOMEM");
    PASS("触发表容量上限");
}

/* ── D8 Lamport 跨重启持久化（V0.8 / V8-17 / D-2）── */
static void test_clock_persist(void)
{
#if EOS_SUB_RUNTIME
    fnd_config_reset();
    dist_clock_reset_ram();

    uint32_t before = dist_clock();
    CHECK(dist_kv_set("persist", 11) == FND_OK, "首次写失败");
    uint32_t after = dist_clock();
    CHECK(after == before + 1u, "时钟应 +1（before=%u after=%u）",
          (unsigned)before, (unsigned)after);

    uint32_t persisted = 0;
    CHECK(fnd_config_get_u32("dist.clock", &persisted, 0u) == FND_OK,
          "dist.clock 未写入配置层");
    CHECK(persisted == after, "持久值应等于当前时钟（%u != %u）",
          (unsigned)persisted, (unsigned)after);

    /* 模拟重启：内存时钟归 1，持久层保留 */
    dist_clock_reset_ram();
    CHECK(dist_clock() == after, "重启后应从持久层恢复时钟（%u != %u）",
          (unsigned)dist_clock(), (unsigned)after);

    /* 重启后的本地写入 seq 必须大于重启前，才能压过对端旧值 */
    uint32_t pre = after;
    CHECK(dist_kv_set("persist", 22) == FND_OK, "重启后写失败");
    uint32_t v = 0;
    CHECK(dist_kv_get("persist", &v) == FND_OK && v == 22, "值不对（%u）", (unsigned)v);
    CHECK(dist_clock() > pre, "重启后时钟应继续前进（%u <= %u）",
          (unsigned)dist_clock(), (unsigned)pre);

    /* 对端旧帧（seq = 重启前那次写的 seq）不能覆盖重启后的新值 */
    uint8_t buf[DIST_KEY_MAX + 4u];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, "persist", 8);
    buf[DIST_KEY_MAX] = 99;
    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = 2;
    f.hdr.dst_node = dist_node_id();
    f.hdr.type     = DIST_FRAME_KV_SET;
    f.hdr.seq      = pre - 1u;       /* 重启前那次写入的时间戳 */
    f.hdr.len      = (uint16_t)sizeof(buf);
    memcpy(f.payload, buf, sizeof(buf));
    uint8_t wire[DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    int n = dist_serialize(&f, wire, (uint16_t)sizeof(wire));
    CHECK(n > 0, "序列化失败");
    CHECK(dist_on_frame(wire, (uint16_t)n) == FND_OK, "收帧失败");
    CHECK(dist_kv_get("persist", &v) == FND_OK && v == 22,
          "旧 seq 不该覆盖重启后的写入（实为 %u）", (unsigned)v);
    PASS("Lamport 跨重启：持久层恢复，旧帧不再压住新写入");
#else
    printf("  skip  Lamport 持久化（runtime 集未启用）\n");
#endif
}

/* ── 构造并投递一帧来自 src 节点的 KV_SET（不经过本地发送）── */
static int send_kv_frame(uint8_t src, uint32_t seq, const char *key, uint32_t value)
{
    uint8_t buf[DIST_KEY_MAX + 4u];
    memset(buf, 0, sizeof(buf));
    memcpy(buf, key, strlen(key) + 1u);
    buf[DIST_KEY_MAX]      = (uint8_t)(value & 0xFFu);
    buf[DIST_KEY_MAX + 1u] = (uint8_t)((value >> 8) & 0xFFu);
    buf[DIST_KEY_MAX + 2u] = (uint8_t)((value >> 16) & 0xFFu);
    buf[DIST_KEY_MAX + 3u] = (uint8_t)((value >> 24) & 0xFFu);

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = src;
    f.hdr.dst_node = dist_node_id();
    f.hdr.type     = DIST_FRAME_KV_SET;
    f.hdr.seq      = seq;
    f.hdr.len      = (uint16_t)sizeof(buf);
    memcpy(f.payload, buf, sizeof(buf));

    uint8_t wire[DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    int n = dist_serialize(&f, wire, (uint16_t)sizeof(wire));
    if (n <= 0) return FND_E_STATE;
    return dist_on_frame(wire, (uint16_t)n);
}

/* ── D9 三节点 LWW：seq 相同按 node 裁决，本地后续写入能赢回（G-5 欠测）── */
static void test_multi_node_lww(void)
{
#if EOS_SUB_RUNTIME
    fnd_config_reset();
#endif
    dist_clock_reset_ram();

    uint32_t v = 0;
    CHECK(dist_kv_set("three", 1) == FND_OK, "本地写失败");

    CHECK(send_kv_frame(2, 100, "three", 2) == FND_OK, "node2 帧失败");
    CHECK(dist_kv_get("three", &v) == FND_OK && v == 2, "node2 更大 seq 应生效（%u）",
          (unsigned)v);

    CHECK(send_kv_frame(3, 100, "three", 3) == FND_OK, "node3 帧失败");
    CHECK(dist_kv_get("three", &v) == FND_OK && v == 3,
          "seq 相同应按 node 裁决（node3 > node2，实为 %u）", (unsigned)v);

    CHECK(send_kv_frame(2, 100, "three", 4) == FND_OK, "node2 同 seq 旧节点帧失败");
    CHECK(dist_kv_get("three", &v) == FND_OK && v == 3,
          "较小 node 的同 seq 写入不该覆盖（实为 %u）", (unsigned)v);

    CHECK(send_kv_frame(4, 99, "three", 5) == FND_OK, "node4 旧 seq 帧失败");
    CHECK(dist_kv_get("three", &v) == FND_OK && v == 3,
          "更小 seq 不该覆盖（实为 %u）", (unsigned)v);

    /* 收到 node3 的 seq=100 后时钟被抬到 ≥101，本地再写必须赢 */
    CHECK(dist_kv_set("three", 6) == FND_OK, "本地写回失败");
    CHECK(dist_kv_get("three", &v) == FND_OK && v == 6,
          "三节点场景本地写入应赢回（实为 %u）", (unsigned)v);
    PASS("三节点 LWW：同 seq 按 node 裁决，本地写入可赢回");
}

/* ── D10 dist_kv_sync 时序：逐条发送、用条目自己的 seq、不消耗 Lamport 时钟 ── */
static int      g_cap_n;
static uint8_t  g_cap_wire[DIST_KV_MAX][DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
static uint16_t g_cap_len[DIST_KV_MAX];

static int cap_link(const uint8_t *buf, uint16_t len)
{
    if (buf == NULL || len == 0u) return FND_E_INVAL;
    if (g_cap_n < (int)DIST_KV_MAX && len <= (uint16_t)sizeof(g_cap_wire[0])) {
        memcpy(g_cap_wire[g_cap_n], buf, len);
        g_cap_len[g_cap_n] = len;
        g_cap_n++;
    }
    return FND_OK;
}

static void test_kv_sync_timing(void)
{
    CHECK(dist_kv_set("sync.a", 11) == FND_OK, "写 sync.a 失败");
    CHECK(dist_kv_set("sync.b", 22) == FND_OK, "写 sync.b 失败");

    CHECK(dist_set_link(cap_link) == FND_OK, "注入抓包链路失败");
    g_cap_n = 0;

    uint32_t n_entries = dist_kv_count();
    uint32_t clock_before = dist_clock();
    CHECK(dist_kv_sync(2) == FND_OK, "dist_kv_sync 失败");
    uint32_t clock_after = dist_clock();

    CHECK((uint32_t)g_cap_n == n_entries, "应逐条发送 %u 帧，实发 %d",
          (unsigned)n_entries, g_cap_n);
    CHECK(clock_after == clock_before, "sync 不该消耗 Lamport 时钟（%u -> %u）",
          (unsigned)clock_before, (unsigned)clock_after);

    for (int i = 0; i < g_cap_n; i++) {
        dist_frame_t f;
        CHECK(dist_deserialize(g_cap_wire[i], g_cap_len[i], &f) == FND_OK, "帧 %d 解析失败", i);
        CHECK(f.hdr.src_node == dist_node_id(), "帧 %d src 不对", i);
        CHECK(f.hdr.dst_node == 2u, "帧 %d dst 应为 2", i);
        CHECK(f.hdr.type == DIST_FRAME_KV_SET, "帧 %d 类型不对", i);
    }

    /* 再次同步：帧数、顺序、seq 必须完全一致（说明用的是条目时间戳而不是新 tick） */
    uint8_t  first_wire[DIST_KV_MAX][DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    uint16_t first_len[DIST_KV_MAX];
    int first_n = g_cap_n;
    for (int i = 0; i < first_n; i++) {
        memcpy(first_wire[i], g_cap_wire[i], g_cap_len[i]);
        first_len[i] = g_cap_len[i];
    }
    g_cap_n = 0;
    CHECK(dist_kv_sync(2) == FND_OK, "第二次 sync 失败");
    CHECK(g_cap_n == first_n, "两次 sync 帧数不一致（%d vs %d）", g_cap_n, first_n);
    for (int i = 0; i < first_n && i < g_cap_n; i++) {
        CHECK(g_cap_len[i] == first_len[i] &&
              memcmp(g_cap_wire[i], first_wire[i], first_len[i]) == 0,
              "帧 %d 两次 sync 内容不一致（seq 不应重算）", i);
    }

    (void)dist_set_link(loop_link);
    PASS("dist_kv_sync：逐条发送、不消耗时钟、重复同步内容一致");
}

/* ── D11 EOS_DIST_PEER_ID 行为（G-5 欠测）＋ 节点号边界 ── */
static void test_peer_id(void)
{
    CHECK(dist_peer_id(1, 0) == 2u, "自动推导 node1 的对端应为 2");
    CHECK(dist_peer_id(2, 0) == 1u, "自动推导 node2 的对端应为 1");
    CHECK(dist_peer_id(3, 0) == 1u, "自动推导 node3 默认对端 1");
    CHECK(dist_peer_id(1, 3) == 3u, "显式 EOS_DIST_PEER_ID=3 应生效");
    CHECK(dist_peer_id(2, 3) == 3u, "显式指定优先于自动推导");

    CHECK(dist_set_node_id(0) == FND_E_INVAL, "节点号 0 应拒绝（哨兵值）");
    CHECK(dist_set_node_id((uint8_t)DIST_NODE_MAX) == FND_E_INVAL, "节点号越界应拒绝");
    CHECK(dist_set_node_id((uint8_t)DIST_BROADCAST) == FND_E_INVAL, "广播地址不可作节点号");
    PASS("peer_id 推导 / 显式指定 / 节点号边界");
}

int main(void)
{
    printf("══ dist 用例 ══\n");

    /* 先配节点号再跑：默认 DIST_NODE_LOCAL(0) 是"没配号"的哨兵值，
     * 发出去的帧会被 dist_on_frame 的源地址校验拒绝（见 D6 的说明）。
     * 真实固件里这一步由 dist_node_boot 调 dist_set_node_id 完成。 */
    if (dist_set_node_id(1) != FND_OK) {
        printf("  FAIL 设置节点号失败，后续用例无法进行\n");
        return 1;
    }

    test_serialize();
    test_no_link();
    test_kv();
    test_lww();
    test_lamport();
    test_trigger();
    test_capacity();
    test_multi_node_lww();
    test_kv_sync_timing();
    test_clock_persist();
    test_peer_id();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
