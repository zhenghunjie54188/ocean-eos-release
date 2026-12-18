/*
 * net_lwip.c —— 把 lwIP 的 socket API 适配成 fnd_net 后端（V0.2 / W3）
 *
 * 这里是"lwIP 世界"与"项目世界"的边界。只做两件事：
 *   1. 拉起协议栈（tcpip_init），并把就绪事件同步给调用者
 *   2. 把 8 个 socket 操作翻译到 lwip_* 命名空间
 *
 * 语义约定（与 fnd_net.h 一致）：
 *   send/recv 返回**实际字节数**（>0）；0 = 对端关闭；负值 = 错误码
 *   accept 返回新 fd，失败返回 FND_SOCK_INVALID
 *   超时与"连接断了"必须区分：前者可重试，后者不能
 *
 * 超时判定为什么不看 errno：
 *   lwIP 的 errno 是全局变量（非线程局部），多任务下会被别的任务覆盖，
 *   据此判断超时会偶发误判。改用 SO_ERROR：为 0 说明连接没坏，
 *   收不到数据只可能是超时。这条取舍有代价（极少数协议错误会被归为超时），
 *   但比"随机把超时当断开"要好。
 */

#include <stddef.h>
#include <string.h>

#include "net.h"
#include "fnd_ext.h"
#include "fnd_err.h"    /* FND_* 错误码：显式引，不靠传递 */    /* 扩展点：net 后端注册（不引 fnd_net.h）*/
#include "samgr.h"

#include "lwip/sockets.h"
#include "lwip/tcpip.h"
#include "lwip/def.h"

#include "kal.h"

#include <errno.h>

#define NET_INIT_TIMEOUT_US  2000000u    /* 协议栈起不来 = 配置或内存有问题，2 s 足够暴露 */
#define NET_SEM_MEM          256u

static uint8_t    g_up;
static int        g_last_errno;
static osal_sem_t g_init_sem;
static uint8_t    g_sem_mem[NET_SEM_MEM];

/* ─────────────────────────── 工具 ─────────────────────────── */

static void tcpip_ready(void *arg)
{
    (void)arg;
    (void)osal_sem_post(g_init_sem);
}

static void set_timeouts(int s, uint32_t rcv_ms, uint32_t snd_ms)
{
    struct timeval tv;

    if (rcv_ms != 0u) {
        tv.tv_sec  = (long)(rcv_ms / 1000u);
        tv.tv_usec = (long)((rcv_ms % 1000u) * 1000u);
        (void)lwip_setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }
    if (snd_ms != 0u) {
        tv.tv_sec  = (long)(snd_ms / 1000u);
        tv.tv_usec = (long)((snd_ms % 1000u) * 1000u);
        (void)lwip_setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    }
}

/* 连接是否还活着：SO_ERROR 为 0 表示没坏，收不到数据只可能是超时 */
int net_last_errno(void)
{
    return g_last_errno;
}

static int alive(int s)
{
    int err = 0;
    socklen_t len = (socklen_t)sizeof(err);
    if (lwip_getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &len) != 0) return 0;
    return (err == 0) ? 1 : 0;
}

static void fill_addr(struct sockaddr_in *sa, uint32_t ip_be, uint16_t port)
{
    memset(sa, 0, sizeof(*sa));
    sa->sin_family = AF_INET;
    sa->sin_port   = lwip_htons(port);            /* 端口：主机序数值 → 网络序存放 */

    /*
     * 地址：fnd_net_ip4() 给的是"逻辑值"（127.0.0.1 => 0x7F000001），
     * 与机器字节序无关；而 s_addr 要求按网络字节序**存放**，必须再过一次 htonl。
     *
     * 漏这一步的症状极具误导性：0x7F000001 在小端机上内存是 01 00 00 7F，
     * lwIP 解读成 1.0.0.127，于是 ip4_route 找不到路由、connect 返回
     * EHOSTUNREACH，而端口却是对的（端口用了 lwip_htons）——看起来像"路由问题"。
     */
    sa->sin_addr.s_addr = lwip_htonl(ip_be);
}

/* ─────────────────────────── 后端实现 ─────────────────────────── */

static int be_socket(int type)
{
    int t = (type == FND_SOCK_DGRAM) ? SOCK_DGRAM : SOCK_STREAM;
    int s = lwip_socket(AF_INET, t, 0);
    if (s < 0) return FND_SOCK_INVALID;

    /* 默认开地址复用：设备重启后立刻重连、以及测试里复用端口都要它。
       失败不致命（LWIP_SO_REUSE=0 时 setsockopt 会返回错误），忽略即可。 */
    int on = 1;
    (void)lwip_setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    return s;
}

static int be_connect(int s, uint32_t ip_be, uint16_t port, uint32_t timeout_ms)
{
    struct sockaddr_in sa;
    fill_addr(&sa, ip_be, port);

    if (timeout_ms != 0u && timeout_ms != FND_NET_WAIT_FOREVER)
        set_timeouts(s, timeout_ms, timeout_ms);

    g_last_errno = 0;
    if (lwip_connect(s, (struct sockaddr *)&sa, (socklen_t)sizeof(sa)) != 0) {
        g_last_errno = errno;
        return alive(s) ? FND_NET_E_TIMEOUT : FND_NET_E_IO;
    }

    return FND_OK;
}

static int be_bind(int s, uint32_t ip_be, uint16_t port)
{
    struct sockaddr_in sa;
    fill_addr(&sa, ip_be, port);
    return (lwip_bind(s, (struct sockaddr *)&sa, (socklen_t)sizeof(sa)) == 0)
         ? FND_OK : FND_NET_E_IO;
}

static int be_listen(int s, int backlog)
{
    return (lwip_listen(s, backlog) == 0) ? FND_OK : FND_NET_E_IO;
}

static int be_accept(int s, uint32_t timeout_ms)
{
    if (timeout_ms != 0u && timeout_ms != FND_NET_WAIT_FOREVER)
        set_timeouts(s, timeout_ms, 0u);

    int c = lwip_accept(s, NULL, NULL);
    return (c < 0) ? FND_SOCK_INVALID : c;
}

static int be_send(int s, const void *buf, size_t len, uint32_t timeout_ms)
{
    if (timeout_ms != 0u && timeout_ms != FND_NET_WAIT_FOREVER)
        set_timeouts(s, 0u, timeout_ms);

    int n = lwip_send(s, buf, len, 0);
    if (n < 0) {
        g_last_errno = errno;
        return alive(s) ? FND_NET_E_TIMEOUT : FND_NET_E_IO;
    }
    return n;
}

static int be_recv(int s, void *buf, size_t len, uint32_t timeout_ms)
{
    if (timeout_ms != 0u && timeout_ms != FND_NET_WAIT_FOREVER)
        set_timeouts(s, timeout_ms, 0u);

    int n = lwip_recv(s, buf, len, 0);
    if (n < 0) {
        g_last_errno = errno;
        return alive(s) ? FND_NET_E_TIMEOUT : FND_NET_E_IO;
    }
    return n;                      /* 0 = 对端关闭 */
}

static int be_close(int s)
{
    return (lwip_close(s) == 0) ? FND_OK : FND_NET_E_IO;
}

static const fnd_net_backend_t g_lwip_backend = {
    .socket  = be_socket,
    .connect = be_connect,
    .bind    = be_bind,
    .listen  = be_listen,
    .accept  = be_accept,
    .send    = be_send,
    .recv    = be_recv,
    .close   = be_close,
};

/* ─────────────────────────── 对外 ─────────────────────────── */

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
static const net_svc_t g_net_svc = {
    .init       = net_init,
    .up         = net_up,
    .last_errno = net_last_errno,
};

static uint8_t g_net_svc_inited;

int net_init(void);

static int net_svc_on_start(void *ctx)
{
    (void)ctx;
    if (g_net_svc_inited) return FND_OK;
    if (net_init() != NET_OK) return FND_E_STATE;
    g_net_svc_inited = 1u;
    return FND_OK;
}

static const samgr_ops_t g_net_svc_ops = { net_svc_on_start, NULL, NULL };

static const samgr_sa_desc_t g_net_svc_desc = {
    .id         = SA_ID_NET,
    .deps       = (const samgr_id_t[]){ SA_ID_DEVMGR, 0 },  /* MAC 设备由 devmgr 枚举 */
    .name       = "net",
    .iface_type = NET_SVC_IFACE,
    .stage      = (uint8_t)SAMGR_STAGE_DEVICE,
    .flags      = (uint8_t)SA_F_AUTO,   /* V0.9 D-7：迁 AUTO 编排（deps devmgr） */
    .ops        = &g_net_svc_ops,
    .iface      = &g_net_svc,
};

int net_register(void)
{
    int rc = samgr_register(&g_net_svc_desc);
    return (rc == FND_OK || rc == FND_E_STATE) ? FND_OK : rc;
}

int net_init(void)
{
    if (g_up) return NET_OK;
    if (osal_sem_create_static(&g_init_sem, "net_up", 0u, 1u, g_sem_mem) != OSAL_OK)
        return NET_E_STATE;

    tcpip_init(tcpip_ready, NULL);

    if (osal_sem_wait(g_init_sem, NET_INIT_TIMEOUT_US) != OSAL_OK) {
        /* 超时说明协议栈线程没起来：多半是 sys_arch 的池子或栈配小了。
           不在这里重试——重试只会把问题掩盖成更晚的失败。 */
        return NET_E_TIMEOUT;
    }

    if (fnd_net_backend_register(&g_lwip_backend) != FND_OK) return NET_E_STATE;

    g_up = 1;
    /* V0.9 D-7：编排路径由 run_stage→on_start 负责；直接调 init 保持“init 后即 READY”
       （register_ready，不遍历 deps；单测/组件直调未走完整启动序列时与 V0.8 一致） */
    g_net_svc_inited = 1u;
    (void)samgr_register_ready(&g_net_svc_desc);
    return NET_OK;
}

int net_up(void)
{
    return g_up ? 1 : 0;
}

uint32_t net_loopback_ip(void)
{
    return fnd_net_ip4(127, 0, 0, 1);
}
