/**
 * @file dist.h
 * @brief 分布式子系统（软总线 + KV 同步 + 跨节点触发）
 * @ingroup group_fnd_enh
 */

/*
 * dist.h —— 分布式子系统（软总线 + KV 同步 + 跨节点触发）
 *
 * MCU 的裁剪线（写死，不得扩张）：
 *   软总线   板内多核邮箱 + 板间 UART/ETH 最小帧
 *   KV 同步  单 key 版本号 + LWW，容量 ≤ 64 条
 *   调度     跨核/跨节点触发预注册回调
 *
 * 明确不做：设备发现、自动组网、TLS、任务迁移、多版本合并、跨设备查询。
 * 这些在 MCU 上没有前提（无 MMU、无文件系统、RAM 以 KB 计）。
 *
 * 与 ipc 的关系：
 *   ipc-msg 是"同镜像内的调用通道"，dist 是"跨节点的传输"。
 *   本子系统不依赖 ipc，也不被 ipc 依赖 —— 两者都只依赖 KAL 与 HDI。
 *   需要把它们串起来时由应用层注入链路（dist_set_link），系统层不预设。
 *
 * 链路注入：
 *   帧怎么发出去，由调用方提供（UART / ETH / 核间邮箱）。
 *   未注入链路时，dist_kv_set 只改本地，dist_kv_sync / dist_sched_trigger
 *   返回 FND_E_STATE —— 明确失败，不假装成功。
 */

#ifndef DIST_H
#define DIST_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DIST_NODE_LOCAL     0u          /* 默认节点号（也是"自己"的缺省值） */
#define DIST_NODE_MAX       8u
#define DIST_BROADCAST      0xFFu       /* dst_node 的通配值：谁都收 */
#define DIST_PAYLOAD_MAX    96u
/* V0.9 三性：节点本地表容量编译期可覆盖（不参与线格式；默认值不变） */
#ifndef DIST_KV_MAX
#define DIST_KV_MAX         64u
#endif
#ifndef DIST_TASK_MAX
#define DIST_TASK_MAX       8u
#endif
#define DIST_KEY_MAX        16u

/* 帧头 10 字节：src / dst / type / flags / seq(u32) / len(u16)
 *
 * seq 为什么是 32 位而不是 16 位：
 *   16 位 Lamport 时钟在 65536 次本地写入后回绕。按 dist_kv_set 每 2 秒一次算，
 *   连续运行 **36 小时**就会撞上。回绕之后本地新写入的时间戳（1、2、3…）小于
 *   对端记住的旧值（0xFFFF…），那条 key 就再也改不动 —— 且对端也回绕之前不会自愈。
 *   这不是"理论边界"，是跑满一天半就会发生的现场故障。
 *   32 位把周期推到 42 亿次（按 2 秒一次算 ≈ 272 年），实际等于不存在。
 *   代价：帧头 +2 字节，每帧多 2 B。 */
#define DIST_HDR_SIZE       10u

/* ⚠ 信任模型（必须知道，不是缺陷）
 *
 * Lamport 时钟**完全信任入站帧的时间戳**：任何能接入总线的节点发一个
 * seq=0xFFFFFFFF，就能把本机时钟顶到那个水平，此后本地写入再也赢不了它。
 *
 * 这是 Lamport 的固有假设（参与者不撒谎），不是实现疏忽。要防它得先回答
 * "谁有权接入这条总线" —— 鉴权、白名单、帧签名，那是另一个层面的设计。
 * MCU 单板双机的场景里加这些没有收益，所以这里只记录：
 * 总线上出现一个行为异常的节点时，先怀疑它，而不是先怀疑 LWW 实现。 */

typedef struct {
    uint8_t  src_node;
    uint8_t  dst_node;
    uint8_t  type;        /* dist_frame_type_t */
    uint8_t  flags;       /* 保留，置 0 */
    uint32_t seq;         /* Lamport 逻辑时钟：发起方的写入序，LWW 与去重都用它 */
    uint16_t len;         /* payload 有效字节数 */
} dist_hdr_t;

/* 帧类型。**只有两类** —— 曾经有一个 DIST_FRAME_PING(3)，但从未有发送方：
 * 存活判断走 RTT 探针（TRIGGER + ACK），再挂一套心跳就是两套机制互相打架，
 * 排查时说不清"到底是谁判的对端掉线"。删掉而不是留着"备用"。 */
typedef enum {
    DIST_FRAME_KV_SET = 1,   /* payload: key[16] + u32 值 */
    DIST_FRAME_TRIGGER = 2   /* payload: u16 task_id + 数据 */
} dist_frame_type_t;

typedef struct {
    dist_hdr_t hdr;
    uint8_t    payload[DIST_PAYLOAD_MAX];
} dist_frame_t;

/* 链路发送：把已序列化好的字节送出去。返回 FND_OK 表示已交给链路。 */
typedef int (*dist_link_send_fn)(const uint8_t *buf, uint16_t len);

/* ============================ 软总线 ============================ */

/* 设置本节点号（1..DIST_NODE_MAX-1）。默认 DIST_NODE_LOCAL(0)。
 *
 * 为什么需要它：帧头的 src_node 与 KV 的 LWW 裁决位都取这个值。之前写死
 * DIST_NODE_LOCAL，两个节点发出来的帧 src 全是 0 —— 收方既分不清谁改的，
 * LWW 在 seq 相同时也无法裁决（两边 node 相同，谁都不覆盖谁）。
 * 单节点回环永远看不出来，两节点一上就退化成"先到的赢"。
 *
 * @pre  id 在 1..DIST_NODE_MAX-1，且不得等于 DIST_BROADCAST
 * @isr  禁止（应在链路建立前调用一次） */
int dist_set_node_id(uint8_t id);

/* 当前节点号（诊断） */
uint8_t dist_node_id(void);

/* 计算对端节点号（板级 EOS_DIST_PEER_ID 的纯函数形式，便于单测）。
 *   peer_override != 0 → 显式指定（三节点以上拓扑必须这样给）；
 *   peer_override == 0 → 两节点默认推导：1 ↔ 2，其余节点默认对端 1。
 * @pre  node_id 在 1..DIST_NODE_MAX-1
 * @post 返回 1..DIST_NODE_MAX-1；不修改任何内部状态
 * @isr  允许（纯函数） */
uint8_t dist_peer_id(uint8_t node_id, uint8_t peer_override);

/* 注入链路。传 NULL 解除。
 * @pre   fn 静态生命周期；不得在中断里调用会阻塞的实现
 * @post  跨节点能力可用；dist_link_ready() 返回 1
 * @isr   禁止 */
int dist_set_link(dist_link_send_fn fn);

/* 是否已接入链路 */
int dist_link_ready(void);

/* 收帧入口：链路收到完整一帧后调用。
 *
 * 会做三件事：过滤目的地址 → 抬本地逻辑时钟 → 按类型更新 KV 或派发触发回调。
 * 触发回调是**调用方注册的任意函数**，它可能发帧（例如"收到请求就回 ACK"），
 * 而发帧会走到链路出口的阻塞写。所以本函数**不能在中断里调用** ——
 * 除非能证明所有已注册回调都不发帧。
 *
 * 现状：唯一的调用点是 `dist_node.c` 的 1 ms 轮询任务（任务上下文），
 * 所以这条约束当前成立。将来若改成"串口中断收字节 → 直接 feed"，
 * 正确做法是给链路出口加**异步出口队列**（ISR 里只入队、任务里出队写），
 * 而不是放宽这条约束 —— 阻塞写在 ISR 里会顶住整个中断优先级组。 */
int dist_on_frame(const uint8_t *buf, uint16_t len);

/* 主动发一帧（底层用，一般由 kv_sync / sched_trigger 调）
 * @isr  禁止 */
int dist_send(uint8_t dst_node, uint8_t type, const void *payload, uint16_t len);

/* 把一帧序列化成字节（供链路实现复用）
 * @post 返回写入的字节数；buf 不足返回负值
 * @isr  允许 */
int dist_serialize(const dist_frame_t *f, uint8_t *buf, uint16_t cap);

/* 从字节反序列化
 * @post 返回 0 或负错误码
 * @isr  允许 */
int dist_deserialize(const uint8_t *buf, uint16_t len, dist_frame_t *out);

/* 注册进 SAMGR（SA_ID_DIST）。
 *
 * 为什么不自动注册：dist 属可裁集，裁掉 dist.c 时若还有代码引用它，
 * 会变成链接错误。由应用在启用分布式时显式调一次，比条件编译干净。
 *
 * @post samgr_get(SA_ID_DIST) 返回 dist_ops_t*
 * @isr  禁止 */
int dist_register(void);

/* ============================ KV 同步 ============================ */

/* LWW 的裁决规则（写清楚，免得两节点上各写各的理解）：
 *   每条记录存 (值, 时间戳 seq, 写入者 node)；
 *   seq 是**写入者的 Lamport 逻辑时钟**，不是各自从 1 自增的计数器 ——
 *   后者在两个节点上不可比，B 的新写入会被 A 的旧值永久压住。
 *   合并时按 (seq, node) 字典序取大者；node 只用于 seq 相同的确定性裁决。
 *   任何入站帧都会把本地时钟抬到不低于它的位置，因此"因果上更晚的写入
 *   时间戳一定更大"。代价是节点一旦收到过对端，本地时钟就被抬到对端水平。
 *
 * 写本地并广播（有链路时才广播）。value 限定 32 位：MCU 上足够，
 * 且避免字符串同步带来的长度/编码问题。
 * @post 表满返回 FND_E_NOMEM（以前是静默丢弃）
 * @isr  禁止 */
int dist_kv_set(const char *key, uint32_t value);

/* 读本地。未设置返回 FND_E_NODEV（没有这个条目）。 */
int dist_kv_get(const char *key, uint32_t *out);

/* 请求与某个节点同步（发送本机全部 KV，对方按 LWW 合并） */
int dist_kv_sync(uint8_t dst_node);

/* 本地条目数（诊断） */
uint32_t dist_kv_count(void);

/* 当前 Lamport 逻辑时钟值（诊断 / 单测；下一次本地写入将拿到该值） */
uint32_t dist_clock(void);

/* 仅单测：把内存时钟复位为 1（不碰持久层），模拟重启后由持久层恢复。
 * 下一次 tick/observe 会从 fnd_config("dist.clock") 重新载入。 */
void dist_clock_reset_ram(void);

/* ============================ 跨节点触发 ============================ */

typedef void (*dist_trigger_fn)(uint8_t from_node, const void *arg, uint16_t len);

/* 注册可被远端触发的任务（本机）
 * @pre  task_id 非 0；fn 非空
 * @isr  禁止 */
int dist_sched_register(uint16_t task_id, dist_trigger_fn fn);

/* 触发远端节点上的任务
 * @isr  禁止 */
int dist_sched_trigger(uint8_t dst_node, uint16_t task_id,
                       const void *arg, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* DIST_H */
