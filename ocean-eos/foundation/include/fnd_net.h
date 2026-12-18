/**
 * @file fnd_net.h
 * @brief 网络 socket 抽象（V0.2 / W3）
 * @ingroup group_fnd_hw
 */

/*
 * fnd_net.h —— 网络 socket 抽象（V0.2 / W3）
 *
 * 为什么抽象放在 Foundation 而不是组件里：
 *   ota、未来的 mqtt/http 客户端都需要"发一段字节、收一段字节"。
 *   如果它们直接 include lwIP 头，lwIP 就成了不可替换的依赖——
 *   而本项目存在的意义之一就是"内核/协议栈可替换"。
 *
 * 分工：
 *   foundation/fnd_net.h     抽象（不出现任何 lwIP 类型）
 *   components/communication/net/   后端实现（lwIP），把自己注册进来
 *   上层组件                 只调 fnd_net_*，不知道底层是 lwIP 还是别的
 *
 * 约定（字节序容易踩坑，这里写死）：
 *   - IP 用**逻辑值** uint32（127.0.0.1 => 0x7F000001），与机器字节序无关；
 *     构造一律用 fnd_net_ip4()。**不要**自己 htonl——转换由后端做到 s_addr 里
 *   - 端口用**主机序** uint16（18080 就写 18080），转换同样由后端做
 *   - 即：调用方只管"人类写的那个数"，字节序全部在 components/net 收口
 *   - 超时单位 ms；FND_NET_WAIT_FOREVER 表示永久
 *   - 失败返回负值，见 FND_NET_E_*
 */

#ifndef FND_NET_H
#define FND_NET_H

#include <stddef.h>
#include <stdint.h>
#include "fnd_ext.h"   /* net 后端扩展点已迁出：组件实现，服务层调用 */

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 错误码 FND_NET_E_* / FND_NET_WAIT_FOREVER / FND_SOCK_* 已迁到 fnd_ext.h ——
 * 后端实现（net_lwip）需要它们，而组件只允许引扩展点头。 */

/* 句柄：由后端定义语义，上层只当不透明整数 */



/** @brief 是否已有后端可用 */
int fnd_net_ready(void);

int fnd_net_socket(int type);
int fnd_net_connect(fnd_sock_t s, uint32_t ip_be, uint16_t port, uint32_t timeout_ms);
int fnd_net_bind(fnd_sock_t s, uint32_t ip_be, uint16_t port);
int fnd_net_listen(fnd_sock_t s, int backlog);
fnd_sock_t fnd_net_accept(fnd_sock_t s, uint32_t timeout_ms);
int fnd_net_send(fnd_sock_t s, const void *buf, size_t len, uint32_t timeout_ms);
int fnd_net_recv(fnd_sock_t s, void *buf, size_t len, uint32_t timeout_ms);
int fnd_net_close(fnd_sock_t s);

#ifdef __cplusplus
}
#endif

#endif /* FND_NET_H */
