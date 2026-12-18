/*
 * test_exam_net.c —— 阶段性体检 · 网络（回环）
 *
 * 与 tests/net/test_net.c 的分工：那个验语义（超时 vs 断开、未监听端口），
 * 这个测**续航与压力**：
 *   N1 分段收发 2048 B —— 跨多个 segment，校验逐字节一致
 *   N2 连续连接续航     —— 一直连到失败，测出"能连续建几次"，而不是假设它能建 100 次
 *   N3 未监听端口       —— 必须立即失败，不能挂住
 *
 * N2 为什么用"测上限"而不是"断言 100 次都成功"：
 *   lwipopts 里 MEMP_NUM_TCP_PCB = 4，主动关闭后 PCB 会进 TIME_WAIT。
 *   连续建连必然在某个次数上耗尽——这是**已知配置上限**，不是 bug。
 *   体检要输出的是"续航 = N 次"，N 掉到 1 才是回归。
 *
 * 分段收发为什么交错进行（发一块收一块）：
 *   回环上 TCP 收发缓冲都不大，若"先发完 2048 再收"，可能双方互相等对端腾缓冲，
 *   表现为测试自己制造的假死锁。交错是 echo 场景的常规做法。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "net.h"
#include "fnd_net.h"
#include "kal.h"

/* ─────────────────────────── 框架 ─────────────────────────── */

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); fflush(stdout); }

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* ─────────────────────────── 静态内存与夹具 ─────────────────────────── */

#define ALIGN16 __attribute__((aligned(16)))
typedef struct { uint64_t w[64]; }   ALIGN16 tcb_t;
typedef struct { uint64_t w[2048]; } ALIGN16 stack_t;

static tcb_t   g_tcb[2];
static stack_t g_stack[2];
static uint8_t g_sem_mem[2][256];

static osal_sem_t g_ready, g_done;

#define SRV_PORT    19100u
#define DEAD_PORT   19199u

typedef struct {
    uint16_t port;
    int      accepted;
    int      bind_rc;
} srv_ctx_t;

static int send_all(fnd_sock_t s, const void *buf, size_t len, uint32_t to_ms)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        int n = fnd_net_send(s, p + off, len - off, to_ms);
        if (n <= 0) return (n < 0) ? n : FND_NET_E_IO;
        off += (size_t)n;
    }
    return 0;
}

static int recv_all(fnd_sock_t s, void *buf, size_t len, uint32_t to_ms)
{
    uint8_t *p = (uint8_t *)buf;
    size_t off = 0;
    while (off < len) {
        int n = fnd_net_recv(s, p + off, len - off, to_ms);
        if (n <= 0) return (n < 0) ? n : FND_NET_E_CLOSED;
        off += (size_t)n;
    }
    return 0;
}

/* echo 服务：接受连接 → 收多少回多少 → 对端关闭后继续等下一条 */
static void srv_fn(void *arg)
{
    srv_ctx_t *c = (srv_ctx_t *)arg;

    fnd_sock_t l = fnd_net_socket(FND_SOCK_STREAM);
    if (l < 0) { c->bind_rc = -1; osal_sem_post(g_ready); osal_thread_exit(); }

    c->bind_rc = fnd_net_bind(l, 0u, c->port);
    if (c->bind_rc == 0) c->bind_rc = fnd_net_listen(l, 2);
    osal_sem_post(g_ready);
    if (c->bind_rc != 0) { fnd_net_close(l); osal_sem_post(g_done); osal_thread_exit(); }

    for (;;) {
        /* 4 s 内没有新连接就认为体检结束（阶段之间有空档，别设太短） */
        fnd_sock_t s = fnd_net_accept(l, 4000);
        if (s < 0) break;

        c->accepted++;
        uint8_t buf[512];
        for (;;) {
            int n = fnd_net_recv(s, buf, sizeof(buf), 3000);
            if (n <= 0) break;
            if (send_all(s, buf, (size_t)n, 3000) != 0) break;
        }
        (void)fnd_net_close(s);
    }

    (void)fnd_net_close(l);
    osal_sem_post(g_done);
    osal_thread_exit();
}

/* ═══════════════ N1 分段收发 2048 B ═══════════════ */

static void exam_stream_echo(void)
{
    t_begin("N1 分段收发 2048 B（跨 segment）");

    fnd_sock_t c = fnd_net_socket(FND_SOCK_STREAM);
    CHECK(c >= 0, "socket 失败 errno=%d", net_last_errno());
    int rc = fnd_net_connect(c, net_loopback_ip(), (uint16_t)SRV_PORT, 3000u);
    CHECK(rc == FND_OK, "connect 失败 rc=%d errno=%d", rc, net_last_errno());

    uint8_t tx[512], rx[512];
    for (int chunk = 0; chunk < 4; chunk++) {
        for (int i = 0; i < 512; i++)
            tx[i] = (uint8_t)(chunk * 37 + i * 3);

        rc = send_all(c, tx, sizeof(tx), 3000u);
        CHECK(rc == 0, "第 %d 块发送失败 rc=%d", chunk, rc);

        memset(rx, 0, sizeof(rx));
        rc = recv_all(c, rx, sizeof(rx), 3000u);
        CHECK(rc == 0, "第 %d 块接收失败 rc=%d errno=%d", chunk, rc, net_last_errno());
        CHECK(memcmp(tx, rx, sizeof(tx)) == 0, "第 %d 块回显内容不一致", chunk);
    }

    (void)fnd_net_close(c);
    t_pass();
}

/* ═══════════════ N2 连续连接续航 ═══════════════ */

#define CHURN_MAX 10

static void exam_conn_churn(void)
{
    t_begin("N2 连续连接续航（测上限，池耗尽属已知配置）");

    uint8_t tx[128], rx[128];
    for (int i = 0; i < 128; i++) tx[i] = (uint8_t)(i ^ 0x5A);

    int ok = 0, first_err = 0;
    for (int i = 0; i < CHURN_MAX; i++) {
        fnd_sock_t c = fnd_net_socket(FND_SOCK_STREAM);
        if (c < 0) { first_err = -1; break; }

        int rc = fnd_net_connect(c, net_loopback_ip(), (uint16_t)SRV_PORT, 2000u);
        if (rc != FND_OK) {
            first_err = net_last_errno();
            (void)fnd_net_close(c);
            break;
        }

        rc = send_all(c, tx, sizeof(tx), 2000u);
        if (rc != 0) { first_err = net_last_errno(); (void)fnd_net_close(c); break; }

        memset(rx, 0, sizeof(rx));
        rc = recv_all(c, rx, sizeof(rx), 2000u);
        if (rc != 0) { first_err = net_last_errno(); (void)fnd_net_close(c); break; }

        if (memcmp(tx, rx, sizeof(tx)) != 0) { (void)fnd_net_close(c); break; }

        (void)fnd_net_close(c);
        ok++;
    }

    printf("  [N2] 连续成功 %d 次%s%s（errno=%d）\n",
           ok, (ok < CHURN_MAX) ? "，第 " : "（达到上限检查数）",
           (ok < CHURN_MAX) ? "次后失败" : "", first_err);

    /* 续航掉到 1 才是回归；4 左右是 PCB 池（MEMP_NUM_TCP_PCB=4）+ TIME_WAIT 的正常表现 */
    CHECK(ok >= 2, "续航只有 %d 次（PCB 池 4，正常应 >= 2；errno=%d）", ok, first_err);
    t_pass();
}

/* ═══════════════ N3 未监听端口 ═══════════════ */

static void exam_connect_refused(void)
{
    t_begin("N3 未监听端口必须立即失败");

    fnd_sock_t c = fnd_net_socket(FND_SOCK_STREAM);
    CHECK(c >= 0, "socket 失败");

    uint64_t t0 = osal_time_us();
    int rc = fnd_net_connect(c, net_loopback_ip(), (uint16_t)DEAD_PORT, 1500u);
    uint64_t dt_ms = (osal_time_us() - t0) / 1000ull;

    (void)fnd_net_close(c);

    CHECK(rc != FND_OK, "连到无人监听的端口竟然成功（rc=%d）", rc);
    /* 立即 RST 应当在远小于超时的时间内返回；等到 1.5 s 说明被当成"无应答" */
    CHECK(dt_ms < 1200, "失败用了 %lu ms（接近超时值，疑似未收到 RST）",
          (unsigned long)dt_ms);
    printf("  [N3] 失败用时 %lu ms，errno=%d\n",
           (unsigned long)dt_ms, net_last_errno());
    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== 阶段性体检 · 网络（回环）===\n\n");

    if (net_init() != NET_OK) { printf("net_init 失败\n"); return 1; }

    if (osal_sem_create_static(&g_ready, "nrdy", 0, 1, g_sem_mem[0]) != OSAL_OK) return 1;
    if (osal_sem_create_static(&g_done,  "ndone", 0, 1, g_sem_mem[1]) != OSAL_OK) return 1;

    static srv_ctx_t ctx;
    ctx.port = SRV_PORT;
    ctx.accepted = 0;
    ctx.bind_rc = 0;

    osal_thread_cfg_t cfg = { .name = "nsrv", .fn = srv_fn, .arg = &ctx,
                              .stack_bytes = 32 * 1024, .prio = 3, .flags = 0 };
    osal_thread_t ts;
    if (osal_thread_create_static(&ts, &cfg, &g_stack[0], &g_tcb[0]) != OSAL_OK) {
        printf("服务端线程创建失败\n");
        return 1;
    }
    if (osal_sem_wait(g_ready, 3000000) != OSAL_OK || ctx.bind_rc != 0) {
        printf("服务端 bind/listen 失败 rc=%d\n", ctx.bind_rc);
        return 1;
    }

    exam_stream_echo();
    exam_conn_churn();
    exam_connect_refused();

    /* 等服务端自然退出（4 s 无连接），不阻塞太久 */
    (void)osal_sem_wait(g_done, 6000000);
    (void)osal_thread_delete(ts);

    printf("  [srv] 共接受 %d 条连接\n", ctx.accepted);

    printf("\n─────────────────────────────\n");
    printf("EXAM PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
