/*
 * test_net.c —— net 组件验证（V0.2 / W3）
 *
 * 核心验收：**回环 TCP 收发**（报告 §6 W3）。
 *   不依赖真实网卡、不需要 root、不建 tap —— 走的是 lwIP 自己的 loopif，
 *   但完整经过 ip_input → tcp_input → pbuf → netconn 这条真实路径。
 *
 * 为什么必须有回环用例：
 *   只验证"能初始化"没有意义。协议栈最常见的错法是"能起来、收不到"，
 *   而那类问题只有真正发一笔数据才暴露（pbuf 池太小、mbox 深度不够、
 *   sys_arch 的超时单位写错，都会表现为"连上了但读不出来"）。
 *
 * 边界（写清）：
 *   回环不过网卡，所以**不验证** ARP、以太网帧、链路层驱动、真实 RTT。
 *   那些需要 tap/真实 PHY，属 V0.3 上板范围。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "fnd_net.h"
#include "net.h"
#include "kal.h"

#include "lwip/netif.h"
#include "lwip/ip4.h"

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

/* ─────────────────────────── 服务端线程 ─────────────────────────── */

#define SRV_PORT      18080u
#define SRV_PORT2     18082u
#define SRV_STACK     4096u
#define SRV_TCB_MEM   256u
#define WAIT_US       3000000u

typedef struct {
    int mode;        /* 0 = echo；2 = 只 listen 不 accept（制造 recv 超时） */
    int port;
    int got;
    int rc;
} srv_ctx_t;

static uint8_t      g_srv_stack[SRV_STACK] __attribute__((aligned(16)));
static uint8_t      g_srv_tcb[SRV_TCB_MEM];
static osal_thread_t g_srv_thread;
static osal_sem_t   g_srv_done;
static uint8_t      g_sem_mem[256];

/* 服务端"已 listen"信号。不加它会出现：主线程 connect 早于服务端 bind，
   内核直接回 RST，表现为"连接立即失败"（不是超时），而且换个 CPU 就可能不复现。 */
static osal_sem_t   g_srv_ready;
static uint8_t      g_ready_mem[256];

static void srv_thread(void *arg)
{
    srv_ctx_t *c = (srv_ctx_t *)arg;

    fnd_sock_t l = fnd_net_socket(FND_SOCK_STREAM);
    if (l < 0) { c->rc = -1; (void)osal_sem_post(g_srv_done); osal_thread_exit(); }

    /* bind ANY 而不是 127.0.0.1：lwIP 对非 ANY 地址会做"该地址是否属于某个 netif"
       的校验，loopif 这种特殊网卡容易被判不匹配。真实服务器也都是 bind ANY。 */
    if (fnd_net_bind(l, 0u, (uint16_t)c->port) != FND_OK ||
        fnd_net_listen(l, 1) != FND_OK) {
        c->rc = -2;
        (void)fnd_net_close(l);
        (void)osal_sem_post(g_srv_ready);   /* 失败也要放行，否则主线程干等 */
        (void)osal_sem_post(g_srv_done);
        osal_thread_exit();
    }

    (void)osal_sem_post(g_srv_ready);       /* 从这一刻起端口才有人听 */

    /*
     * mode 2：只 listen、不 accept。
     * 验证"收不到数据 → 超时"不需要对方真的 accept：TCP 握手由协议栈完成，
     * 连接照样建立（挂在 backlog 里），只是没人回送字节。
     * 这样能避开"二次 start_server + accept"那条路径的时序残留——
     * 上一版 N4 正是死在那里（connect 被 RST，errno=104）。
     */
    if (c->mode == 2) {
        c->rc = 0;
        (void)osal_thread_sleep_us(800000u, NULL);
        (void)fnd_net_close(l);
        (void)osal_sem_post(g_srv_done);
        osal_thread_exit();
    }

    fnd_sock_t s = fnd_net_accept(l, 2000u);
    if (s < 0) {
        c->rc = -3;
        (void)fnd_net_close(l);
        (void)osal_sem_post(g_srv_done);
        osal_thread_exit();
    }

    char buf[32];
    memset(buf, 0, sizeof(buf));
    int n = fnd_net_recv(s, buf, sizeof(buf) - 1u, 2000u);
    c->got = n;
    c->rc = (n > 0) ? 0 : -4;

    if (c->mode == 0 && n > 0) {
        int sent = fnd_net_send(s, buf, (size_t)n, 2000u);
        if (sent != n) c->rc = -5;
    }

    (void)fnd_net_close(s);
    (void)fnd_net_close(l);
    (void)osal_sem_post(g_srv_done);
    osal_thread_exit();
}

static int start_server(srv_ctx_t *ctx, int mode, int port)
{
    ctx->mode = mode;
    ctx->port = port;
    ctx->got  = 0;
    ctx->rc   = 0;

    osal_thread_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.name        = "tcp_srv";
    cfg.fn          = srv_thread;
    cfg.arg         = ctx;
    cfg.stack_bytes = SRV_STACK;
    cfg.prio        = 5;
    cfg.flags       = 0;

    g_srv_done  = NULL;
    g_srv_ready = NULL;
    if (osal_sem_create_static(&g_srv_done, "srv_done", 0u, 1u, g_sem_mem) != OSAL_OK)
        return -1;
    if (osal_sem_create_static(&g_srv_ready, "srv_rdy", 0u, 1u, g_ready_mem) != OSAL_OK)
        return -1;

    return (osal_thread_create_static(&g_srv_thread, &cfg, g_srv_stack, g_srv_tcb) == OSAL_OK)
         ? 0 : -1;
}

/* ─────────────────────────── 用例 ─────────────────────────── */

/* 打印协议栈看到的网卡，并直接问一次 ip4_route。
 *
 * 注意不能用 ip4addr_ntoa() 连打两个地址：它返回同一个静态缓冲，
 * 两次调用会互相覆盖，看起来像 "mask=127.0.0.1"（实际是 ip 覆盖了 mask）。
 * 这里用 ip4addr_ntoa_r 各自进缓冲。 */
static void dump_netifs(void)
{
    char b1[20], b2[20];

    for (struct netif *n = netif_list; n != NULL; n = n->next) {
        ip4addr_ntoa_r(netif_ip4_addr(n), b1, sizeof(b1));
        ip4addr_ntoa_r(netif_ip4_netmask(n), b2, sizeof(b2));
        printf("  [netif] %c%c ip=%s mask=%s flags=0x%02X up=%d link=%d out=%p\n",
               n->name[0], n->name[1], b1, b2, (unsigned)n->flags,
               (int)netif_is_up(n), (int)netif_is_link_up(n), (void *)n->output);
    }
    printf("  [netif] default=%p\n", (void *)netif_default);

    ip4_addr_t d;
    IP4_ADDR(&d, 127, 0, 0, 1);
    struct netif *r = ip4_route(&d);
    printf("  [route] 127.0.0.1 -> %s\n", (r != NULL) ? "found" : "NULL");
}

static void test_init(void)
{
    t_begin("N1 协议栈初始化");

    int rc = net_init();
    /* 失败码要打出来：-2=信号量建不起（OS 原语不可用），-3=协议栈线程没起来。
       这两种在别的平台上对应完全不同的原因，混在一起会让排查从第一天就跑偏。 */
    CHECK(rc == NET_OK, "net_init 失败：rc=%d（-2=OSAL 原语不可用，-3=协议栈线程未就绪）", rc);
    CHECK(net_up() == 1, "net_up 应为 1");
    CHECK(fnd_net_ready() == 1, "fnd_net 后端未注册");
    CHECK(net_loopback_ip() == fnd_net_ip4(127, 0, 0, 1), "回环地址不对");

    dump_netifs();
    t_pass();
}

static void test_guard(void)
{
    t_begin("N2 参数与句柄保护");

    CHECK(fnd_net_socket(99) == FND_NET_E_ARG, "非法类型未拦住");
    CHECK(fnd_net_connect(-1, net_loopback_ip(), 80u, 100u) == FND_NET_E_ARG, "负句柄未拦住");
    CHECK(fnd_net_recv(-1, NULL, 1, 100u) == FND_NET_E_ARG, "负句柄未拦住");

    t_pass();
}

static void test_echo(void)
{
    t_begin("N3 回环 TCP 收发（W3 验收）");

    static srv_ctx_t ctx;
    CHECK(start_server(&ctx, 0, SRV_PORT) == 0, "服务端线程创建失败");
    CHECK(osal_sem_wait(g_srv_ready, 1000000u) == OSAL_OK, "服务端 1 s 内未进入 listen");
    CHECK(ctx.rc == 0, "服务端 bind/listen 就失败：rc=%d（-1=socket，-2=bind/listen）", ctx.rc);

    fnd_sock_t c = fnd_net_socket(FND_SOCK_STREAM);
    CHECK(c >= 0, "客户端 socket 失败");

    int crc = fnd_net_connect(c, net_loopback_ip(), (uint16_t)SRV_PORT, 2000u);
    CHECK(crc == FND_OK, "连接回环端口失败：rc=%d errno=%d（-4=超时无应答，-3=被拒；errno 111=ECONNREFUSED 无监听）",
          crc, net_last_errno());

    const char *msg = "ping";
    int sent = fnd_net_send(c, msg, strlen(msg), 2000u);
    CHECK(sent == (int)strlen(msg), "发送 %d 字节，期望 %u", sent, (unsigned)strlen(msg));

    char buf[32];
    memset(buf, 0, sizeof(buf));
    int n = fnd_net_recv(c, buf, sizeof(buf) - 1u, 2000u);
    CHECK(n == (int)strlen(msg), "回显 %d 字节，期望 %u（协议栈通了但数据没回来）",
          n, (unsigned)strlen(msg));
    CHECK(memcmp(buf, msg, strlen(msg)) == 0, "回显内容不对：%s", buf);

    (void)fnd_net_close(c);

    /* 等服务端收尾，确保断言的是"整条链都跑完" */
    CHECK(osal_sem_wait(g_srv_done, WAIT_US) == OSAL_OK, "服务端未在 3 s 内结束");
    CHECK(ctx.rc == 0, "服务端返回错误 %d", ctx.rc);
    CHECK(ctx.got == (int)strlen(msg), "服务端收到 %d 字节", ctx.got);

    t_pass();
}

static void test_recv_timeout(void)
{
    t_begin("N4 收不到数据时返回超时而不是断开");

    static srv_ctx_t ctx;
    CHECK(start_server(&ctx, 2, SRV_PORT2) == 0, "服务端线程创建失败");
    CHECK(osal_sem_wait(g_srv_ready, 1000000u) == OSAL_OK, "服务端 1 s 内未进入 listen");
    CHECK(ctx.rc == 0, "服务端 bind/listen 就失败：rc=%d", ctx.rc);

    fnd_sock_t c = fnd_net_socket(FND_SOCK_STREAM);
    CHECK(c >= 0, "客户端 socket 失败");
    int crc = fnd_net_connect(c, net_loopback_ip(), (uint16_t)SRV_PORT2, 2000u);
    CHECK(crc == FND_OK, "连接失败：rc=%d errno=%d", crc, net_last_errno());

    /* 连上了，但对端不会回任何字节：这里必须是 TIMEOUT，不能是 IO（否则上层会误判断线） */
    char buf[8];
    int n = fnd_net_recv(c, buf, sizeof(buf), 300u);
    CHECK(n == FND_NET_E_TIMEOUT, "应返回超时，实际 %d（errno=%d）", n, net_last_errno());

    (void)fnd_net_close(c);
    CHECK(osal_sem_wait(g_srv_done, 3000000u) == OSAL_OK, "服务端未结束");

    t_pass();
}

static void test_connect_refused(void)
{
    t_begin("N5 未监听端口：连接失败");

    fnd_sock_t c = fnd_net_socket(FND_SOCK_STREAM);
    CHECK(c >= 0, "socket 失败");

    /* 1 号端口上什么都没有：lwIP 会回 RST */
    int rc = fnd_net_connect(c, net_loopback_ip(), 1u, 500u);
    CHECK(rc < 0, "连不上的端口竟然返回 %d", rc);

    (void)fnd_net_close(c);
    t_pass();
}

int main(void)
{
    printf("=== net 组件验证（lwIP 2.2 + 回环 TCP）===\n");
    printf("边界：回环不走网卡，ARP/以太网/RTT 需上板（V0.3）\n\n");

    test_init();
    test_guard();
    test_echo();
    test_recv_timeout();
    test_connect_refused();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
