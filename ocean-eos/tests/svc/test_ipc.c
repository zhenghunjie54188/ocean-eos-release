/*
 * test_ipc.c —— 通信子系统用例（V0.7 补）
 *
 * 为什么单独这一份：ipc.c 从 V0.7.0 起就在 foundation/src 里、还注册成了 SA，
 * 但**一个用例都没有**。覆盖率门禁靠 gcovr，缺工具时是 SKIP 不是 FAIL，
 * 于是这 80 行从没被执行过。零调用方 + 零用例是最危险的组合：
 * 改坏了没人知道，也没人会发现"它其实没接上"。
 *
 * 覆盖四条契约：
 *   1. ipc-local 是 samgr_get 的语义收口 —— 服务没就绪就返回 NULL，不说谎
 *   2. ipc-msg 没有传输时必须返回 FND_E_STATE，不假装成功（V0.7 的明确决定）
 *   3. 注入传输后 send 真的调到它，消息内容原样到达
 *   4. 序号分配单调递增、跳过 0（0 保留为"无序号"）
 */

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

#include "kal.h"
#include "fnd_err.h"
#include "samgr.h"
#include "ipc.h"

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

/* ═════════════ I1 ipc-local：未就绪不说谎 ═════════════ */

static int g_fake_iface;

static void test_local(void)
{
    t_begin("I1 ipc-local 与 samgr 同语义");

    samgr_reset();

    /* 没注册：lookup 返回 NULL，wait 超时（不能死等，也不能返回假指针） */
    CHECK(ipc_lookup(SA_ID_LOGR) == NULL, "未注册却拿到了接口");
    CHECK(ipc_ready(SA_ID_LOGR, 0) == FND_E_TIMEOUT, "未注册的 ready 应超时");
    CHECK(ipc_ready(SA_ID_LOGR, 20000) == FND_E_TIMEOUT, "等待未注册服务应超时");

    /* 注册成"即就绪"（组件就是这么注册的），两条路径必须一致 */
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = SA_ID_LOGR;
    d.name       = "log";
    d.iface_type = "log_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_SERVICE;
    d.iface      = &g_fake_iface;
    CHECK(samgr_register_ready(&d) == FND_OK, "注册失败");

    CHECK(ipc_lookup(SA_ID_LOGR) == (void *)&g_fake_iface, "lookup 与注册的接口不一致");
    CHECK(ipc_lookup(SA_ID_LOGR) == samgr_get(SA_ID_LOGR), "ipc_lookup 没有收口到 samgr_get");
    CHECK(ipc_ready(SA_ID_LOGR, 0) == FND_OK, "已就绪的 ready 应返回 OK");

    /* id 0 是非法 ID，必须明确拒绝而不是当成"查第一个" */
    CHECK(ipc_ready(0, 0) == FND_E_INVAL, "id=0 应返回 E_INVAL");

    samgr_reset();
    t_pass();
}

/* ═════════════ I2 ipc-msg：没有传输就明确失败 ═════════════ */

static void test_no_transport(void)
{
    t_begin("I2 无传输时 ipc_send 返回 E_STATE");

    ipc_set_transport(NULL);
    CHECK(ipc_transport_ready() == 0, "初始就不该有传输");

    ipc_msg_t m;
    ipc_msg_init(&m, SA_ID_BASE, SA_ID_LOGR, 0x11u, 1u, "hi", 2u);

    /* 关键契约：没有链路时**不能**返回 OK。返回 OK 会让调用方以为发出去了，
     * 故障表现从"发送失败"变成"对端没反应"，排查成本差一个量级。 */
    CHECK(ipc_send(&m) == FND_E_STATE, "无传输时应返回 E_STATE");

    t_pass();
}

/* ═════════════ I3 注入传输：内容原样到达 ═════════════ */

static int         g_tx_calls;
static ipc_msg_t   g_tx_last;
static int         g_tx_rc = FND_OK;

static int fake_transport(const ipc_msg_t *m)
{
    g_tx_calls++;
    if (m != NULL) g_tx_last = *m;
    return g_tx_rc;
}

static void test_transport(void)
{
    t_begin("I3 注入传输后 send 走通");

    g_tx_calls = 0;
    g_tx_rc = FND_OK;
    memset(&g_tx_last, 0, sizeof(g_tx_last));

    CHECK(ipc_set_transport(fake_transport) == FND_OK, "注入失败");
    CHECK(ipc_transport_ready() == 1, "注入后应为 1");

    const char payload[] = { 'a', 'b', 'c' };
    ipc_msg_t m;
    ipc_msg_init(&m, SA_ID_BASE, SA_ID_LOGR, 0x22u, 7u, payload, 3u);

    CHECK(m.hdr.src == SA_ID_BASE && m.hdr.dst == SA_ID_LOGR, "头字段没填对");
    CHECK(m.hdr.op == 0x22u && m.hdr.seq == 7u, "op/seq 没填对");
    CHECK(m.hdr.len == 3u, "len 应为 3，实得 %u", (unsigned)m.hdr.len);
    CHECK(memcmp(m.payload, payload, 3u) == 0, "payload 没拷贝");

    CHECK(ipc_send(&m) == FND_OK, "send 应成功");
    CHECK(g_tx_calls == 1, "传输被调用 %d 次，应为 1", g_tx_calls);
    CHECK(g_tx_last.hdr.dst == SA_ID_LOGR && g_tx_last.hdr.len == 3u,
          "到达传输的消息头不一致");
    CHECK(memcmp(g_tx_last.payload, payload, 3u) == 0, "到达传输的 payload 不一致");

    /* 传输返回错误要原样透出：吞掉错误等于把链路故障变成"静默丢包" */
    g_tx_rc = FND_E_NOMEM;
    CHECK(ipc_send(&m) == FND_E_NOMEM, "传输的错误码应原样返回");

    /* 参数校验 */
    CHECK(ipc_send(NULL) == FND_E_INVAL, "NULL 应返回 E_INVAL");
    ipc_msg_t bad = m;
    bad.hdr.len = (uint16_t)(IPC_PAYLOAD_MAX + 1u);
    CHECK(ipc_send(&bad) == FND_E_INVAL, "len 超限应返回 E_INVAL");

    /* 解除注入后立刻回到 E_STATE */
    CHECK(ipc_set_transport(NULL) == FND_OK, "解除失败");
    CHECK(ipc_transport_ready() == 0, "解除后应为 0");
    CHECK(ipc_send(&m) == FND_E_STATE, "解除后应返回 E_STATE");

    t_pass();
}

/* ═════════════ I4 消息构造与序号 ═════════════ */

static void test_msg_init_seq(void)
{
    t_begin("I4 msg_init 截断 / seq 单调");

    /* 超长 payload：截断到上限，不能溢出缓冲区（这是最容易写错的一处） */
    uint8_t big[IPC_PAYLOAD_MAX + 32u];
    memset(big, 0xA5, sizeof(big));

    ipc_msg_t m;
    ipc_msg_init(&m, SA_ID_BASE, SA_ID_KV, 1u, 0u, big, (uint16_t)sizeof(big));
    CHECK(m.hdr.len == IPC_PAYLOAD_MAX, "应截断到 %u，实得 %u",
          (unsigned)IPC_PAYLOAD_MAX, (unsigned)m.hdr.len);
    CHECK(m.payload[IPC_PAYLOAD_MAX - 1u] == 0xA5u, "截断后尾部内容不对");

    /* payload 为 NULL + len=0：不拷贝，不能崩 */
    ipc_msg_init(&m, SA_ID_BASE, SA_ID_KV, 2u, 0u, NULL, 0u);
    CHECK(m.hdr.len == 0u, "len 应为 0");

    /* NULL 消息不崩 */
    ipc_msg_init(NULL, SA_ID_BASE, SA_ID_KV, 1u, 1u, NULL, 0u);

    /* seq：1 起、单调、永不返回 0（0 = 无序号） */
    uint16_t s0 = ipc_seq_alloc();
    uint16_t s1 = ipc_seq_alloc();
    CHECK(s0 != 0u && s1 != 0u, "seq 不能为 0");
    CHECK(s1 == (uint16_t)(s0 + 1u), "seq 应递增：%u → %u", (unsigned)s0, (unsigned)s1);

    /* 连抽一批，确认没有一步返回 0 */
    for (int i = 0; i < 64; i++) {
        uint16_t s = ipc_seq_alloc();
        if (s == 0u) {
            t_fail("第 %d 次分配返回了 0", i);
            return;
        }
    }

    t_pass();
}

int main(void)
{
    printf("=== 通信子系统（V0.7 / ipc-local + ipc-msg）===\n");

    test_local();
    test_no_transport();
    test_transport();
    test_msg_init_seq();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");

    return g_fail == 0 ? 0 : 1;
}
