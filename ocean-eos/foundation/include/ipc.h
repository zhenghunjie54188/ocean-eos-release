/**
 * @file ipc.h
 * @brief 通信子系统（本地调用 + 消息通道）
 * @ingroup group_fnd_core
 */

/*
 * ipc.h —— 通信子系统（本地调用 + 消息通道）
 *
 * 与 SAMGR 的分工（不要合并）：
 *   samgr  知道"谁存在"，不传输任何数据
 *   ipc    知道"怎么调用、怎么传参"，不知道谁存在
 *
 * 两层（立项书 §4.2）：
 *   ipc-local   同镜像内两个子系统互相调用 → 拿接口指针直接调，一次间接跳转
 *   ipc-msg     跨核 / 跨节点 → 固定头 + TLV 载荷 + 请求应答配对
 *
 * V0.7.0 的范围：
 *   ipc-local 完整实现（它就是 samgr_get 的语义收口）
 *   ipc-msg   只定义结构与传输注入点。**不写假实现** —— 没有注入传输时
 *             ipc_send 返回 FND_E_STATE，而不是假装成功。
 *
 * 与 dist 的真实关系（更正一处旧说法）：
 *   本文档曾写"真实传输由 V0.7.2 的 dist 提供"。落地后**并非如此**：
 *   dist 自带帧格式（dist.h 的 8 B 头）与链路出口（dist_link → USART2），
 *   直接收发，从未调用 ipc_set_transport。把它接进 ipc-msg 只会多一层转发
 *   与一次复制，对 115200 上的时延没有好处。
 *   所以 ipc-msg 至今**没有使用方**，它的价值是"层已存在"：
 *   将来出现"同镜像内两个子系统要传变长参数"的需求时，有地方可放；
 *   而不是现在为了让这条路"看起来被用过"去硬接一个调用方。
 *
 * 为什么这样切：现在没有跨核/跨节点的实际使用方，
 * 先写一套"看起来能跑"的消息队列只会变成没人用的死代码。
 * 但"层"必须存在 —— 没有它，dist 落地时又会临时往 samgr 里塞传输逻辑。
 */

#ifndef IPC_H
#define IPC_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"
#include "samgr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IPC_PAYLOAD_MAX  128u   /* 单条消息载荷上限；跨节点时受链路 MTU 约束 */

/* 消息头。40 字节以内，便于放在一个链路帧里。
 * 不含校验字段：完整性由链路层（dist-bus）负责，ipc 不做重复的事。 */
typedef struct {
    uint16_t src;     /* 源 SA ID */
    uint16_t dst;     /* 目标 SA ID */
    uint16_t op;      /* 操作码，语义由目标服务定义 */
    uint16_t seq;     /* 请求序号，用于应答配对 */
    uint16_t len;     /* payload 有效字节数，<= IPC_PAYLOAD_MAX */
} ipc_hdr_t;

typedef struct {
    ipc_hdr_t hdr;
    uint8_t   payload[IPC_PAYLOAD_MAX];
} ipc_msg_t;

/* 传输注入：把一条消息送出去。返回 FND_OK 表示已交给链路。
 * 由 dist-bus 或核间邮箱在初始化时注册；不注册则 ipc-msg 不可用。 */
typedef int (*ipc_send_fn)(const ipc_msg_t *m);

/* ============================ ipc-local ============================ */

/* 取服务接口指针。等价于 samgr_get，单独成 API 是为了让调用方看到
 * "我在做一次跨子系统调用"而不是"我在查表"。 */
void *ipc_lookup(samgr_id_t id);

/* 等目标服务就绪 */
int ipc_ready(samgr_id_t id, uint64_t timeout_us);

/* ============================ ipc-msg ============================ */

/* 注册传输实现。传 NULL 解除。
 * @pre  fn 必须是静态生命周期的函数；注册后 ipc 不再引用调用方栈
 * @post ipc_send 可用
 * @isr  禁止 */
int ipc_set_transport(ipc_send_fn fn);

/* 是否已接入传输（诊断用） */
int ipc_transport_ready(void);

/* 发送一条消息。
 * @pre  m 非空；m->hdr.len <= IPC_PAYLOAD_MAX
 * @post 已交给传输层（不保证对端已收到）
 * @isr  允许（只读消息内容，不阻塞） */
int ipc_send(const ipc_msg_t *m);

/* 填一个消息头（不做发送）。seq 由调用方或 seq_alloc 提供。
 * @isr  允许 */
void ipc_msg_init(ipc_msg_t *m, samgr_id_t src, samgr_id_t dst,
                  uint16_t op, uint16_t seq, const void *payload, uint16_t len);

/* 全局序号分配（单调递增，1 起；0 保留为"无序号"）
 * @isr  允许 */
uint16_t ipc_seq_alloc(void);

#ifdef __cplusplus
}
#endif

#endif /* IPC_H */
