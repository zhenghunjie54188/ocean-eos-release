/**
 * @file net.h
 * @brief 网络组件（V0.2 / W3）
 * @ingroup group_comp_net
 */

/*
 * net.h —— 网络组件（V0.2 / W3）
 *
 * 组件职责：把 lwIP 拉起来、把它的 socket 能力适配成 fnd_net 后端。
 * 上层（app / ota / 未来的 mqtt）只认 fnd_net_*，不认 lwIP，也不认本头文件。
 *
 * 裁剪：不含本组件时，fnd_net_ready() 返回 0，上层应据此降级。
 * 本轮不做：DHCP、DNS、TLS、多网卡、IPv6（见立项报告 §3"不目标"）。
 */

#ifndef NET_H
#define NET_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NET_OK        0
#define NET_E_ARG   (-1)
#define NET_E_STATE (-2)   /* 重复初始化 / 未初始化 */
#define NET_E_TIMEOUT (-3) /* 协议栈线程没在预期时间内就绪 */

/**
 * @brief  初始化协议栈并注册 fnd_net 后端
 * @return NET_OK / NET_E_STATE / NET_E_TIMEOUT / 负值
 * @note   会创建一个协议栈线程（栈 3072）；重复调用返回 NET_OK 并直接返回。
 *         回环网卡（127.0.0.1）由 lwIP 的 netif_init 自动创建，不需要额外的网卡驱动。
 */
int net_init(void);

/** @brief 协议栈是否已就绪 */
int net_up(void);

/** @brief 回环地址（网络序），测试与本地联调用 */
uint32_t net_loopback_ip(void);

/**
 * @brief  最近一次 socket 操作失败时的底层 errno
 * @return errno 值；0 表示上次操作没有失败
 * @note   仅供诊断。errno 在 lwipopts 里用的是 libc 的 TLS 版本，
 *         每线程一份，读它是安全的（早先用全局 errno 时不能这么干）。
 */
int net_last_errno(void);

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
#define NET_SVC_IFACE "net"
typedef struct {
    int (*init)(void);
    int (*up)(void);
    int (*last_errno)(void);
} net_svc_t;

#ifdef __cplusplus
}
#endif

#endif /* NET_H */
