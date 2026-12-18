/*
 * net_abst.c —— socket 抽象的转发层（V0.2 / W3）
 *
 * 只做三件事：持有后端指针、检查是否就绪、把调用转出去。
 * 刻意不做重试、不做缓冲、不做协议处理——那些属于后端或上层组件。
 * 这一层一旦长胖，替换协议栈的代价就回来了。
 */

#include <stddef.h>

#include "fnd_net.h"

static const fnd_net_backend_t *g_be;

int fnd_net_backend_register(const fnd_net_backend_t *be)
{
    if (be == NULL) return FND_NET_E_ARG;
    /* 最小可用集：缺任何一个就不接受，避免运行期才发现半残后端 */
    if (be->socket == NULL || be->connect == NULL || be->send == NULL ||
        be->recv == NULL || be->close == NULL)
        return FND_NET_E_ARG;

    g_be = be;
    return FND_OK;
}

int fnd_net_ready(void)
{
    return (g_be != NULL) ? 1 : 0;
}

uint32_t fnd_net_ip4(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    /* 网络序 = 大端：a 在最高字节。不依赖 htonl，避免引入平台头。 */
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)c << 8) | (uint32_t)d;
}

int fnd_net_socket(int type)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (type != FND_SOCK_STREAM && type != FND_SOCK_DGRAM) return FND_NET_E_ARG;
    return g_be->socket(type);
}

int fnd_net_connect(fnd_sock_t s, uint32_t ip_be, uint16_t port, uint32_t timeout_ms)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (s < 0 || port == 0u) return FND_NET_E_ARG;
    return g_be->connect(s, ip_be, port, timeout_ms);
}

int fnd_net_bind(fnd_sock_t s, uint32_t ip_be, uint16_t port)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (s < 0 || g_be->bind == NULL) return FND_NET_E_ARG;
    return g_be->bind(s, ip_be, port);
}

int fnd_net_listen(fnd_sock_t s, int backlog)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (s < 0 || g_be->listen == NULL) return FND_NET_E_ARG;
    return g_be->listen(s, backlog);
}

fnd_sock_t fnd_net_accept(fnd_sock_t s, uint32_t timeout_ms)
{
    if (g_be == NULL || g_be->accept == NULL || s < 0) return FND_SOCK_INVALID;
    return g_be->accept(s, timeout_ms);
}

int fnd_net_send(fnd_sock_t s, const void *buf, size_t len, uint32_t timeout_ms)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (s < 0 || (buf == NULL && len > 0)) return FND_NET_E_ARG;
    return g_be->send(s, buf, len, timeout_ms);
}

int fnd_net_recv(fnd_sock_t s, void *buf, size_t len, uint32_t timeout_ms)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (s < 0 || (buf == NULL && len > 0)) return FND_NET_E_ARG;
    return g_be->recv(s, buf, len, timeout_ms);
}

int fnd_net_close(fnd_sock_t s)
{
    if (g_be == NULL) return FND_NET_E_NOINIT;
    if (s < 0) return FND_NET_E_ARG;
    return g_be->close(s);
}
