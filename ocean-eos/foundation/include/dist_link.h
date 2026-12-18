/**
 * @file dist_link.h
 * @brief 分布式链路的帧流层（把"帧"变成"字节流"，再把字节流还原成帧）
 * @ingroup group_fnd_enh
 */

/*
 * dist_link.h —— 分布式链路的帧流层（把"帧"变成"字节流"，再把字节流还原成帧）
 *
 * 为什么需要单独一层：
 *   dist.h 里的 dist_on_frame 收的是**一帧完整数据**，那是内存视角。
 *   UART / socket / 邮箱都只提供字节流，而且会粘包、断包、丢字节。
 *   把"从字节流里切出完整帧"塞进 dist.c，会让协议逻辑和链路细节缠在一起；
 *   单独一层之后，dist.c 只管 LWW 与触发，链路只管搬运 —— 两边都能单独测。
 *
 * 封包格式（4 字节开销）：
 *   ┌──────┬────────┬──────────────┬──────┐
 *   │ SOF  │ len    │ payload      │ CRC8 │
 *   │ 0x7E │ u16 LE │ len 字节     │ 1 B  │
 *   └──────┴────────┴──────────────┴──────┘
 *   payload 就是 dist_serialize() 的输出（8 B 头 + 载荷）。
 *
 * 为什么要有 SOF 而不只靠 len：
 *   丢了首字节之后，接收侧会把载荷当成新帧头去解，此后整条链路永久错位。
 *   SOF 让接收状态机能在任何时刻重新同步（虽然仍可能误同步，配合 CRC 概率极低）。
 *
 * 为什么 CRC 放在链路层而不是 dist 帧里：
 *   dist 帧是"语义单位"，CRC 是"传输完整性"。换一种链路（比如核间邮箱自带校验）
 *   就不需要 CRC —— 放在 dist 里等于强迫所有链路都做一次冗余校验。
 */

#ifndef DIST_LINK_H
#define DIST_LINK_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"
#include "dist.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DIST_LINK_SOF        0x7Eu
#define DIST_LINK_HDR_SIZE   3u     /* SOF + len(u16) */
#define DIST_LINK_OVERHEAD   4u     /* 上面 3 B + CRC8 */
/* 一帧的 payload 上限 = dist 帧头 + 载荷上限（帧头长度用 dist.h 的常量，
 * 不要在这里再写一个 8 —— 那个数字跟着 seq 位宽一起变过）。 */
#define DIST_LINK_PAYLOAD_MAX (DIST_HDR_SIZE + DIST_PAYLOAD_MAX)
#define DIST_LINK_FRAME_MAX  (DIST_LINK_PAYLOAD_MAX + DIST_LINK_OVERHEAD)

/* 半帧驻留上限：状态机离开 WAIT_SOF 之后，超过这个时间还没凑完整帧就强制复位。
 *
 * 为什么必须有这个超时：115200 下最长一帧（108 B）只要约 9.4 ms，链路正常时
 * 半帧不会停留超过 10 ms。一旦对端掉电/线被拔，接收侧会永远停在 LS_PAYLOAD 等
 * 那几十个字节 —— 此后每一个到达的字节都被当成"上一帧的载荷"吃进缓冲，
 * 表现为"链路看着在收数据，但再也解析不出帧"，而且计数上只有 rx 不涨、
 * drop 也不涨，最难查。100 ms 给了 10 倍余量，又不至于让恢复太慢。 */
#define DIST_LINK_PARTIAL_TIMEOUT_MS 100u

/* 多久没收到任何完整帧算"链路断了"。只用于诊断上报，不参与协议决策。 */
#define DIST_LINK_RX_TIMEOUT_MS      3000u

/* 底层出口：把字节写出去。返回 FND_OK 表示已交给硬件/驱动。
 * UART 侧实现可以是"阻塞写完一行缓冲"，socket 侧是 send()。 */
typedef int (*dist_link_out_fn)(const uint8_t *buf, uint16_t len);

/* ============================ 配置 ============================ */

/* 注入底层出口。传 NULL 解除。 */
void dist_link_set_out(dist_link_out_fn fn);

/* 是否已注入出口（诊断） */
int dist_link_out_ready(void);

/* ============================ 发送 ============================ */

/* 作为 dist_set_link() 的回调：dist 给出序列化好的帧，这里加壳后交给出口。
 * @pre  buf 非空；len <= DIST_LINK_PAYLOAD_MAX
 * @post 已封包并交给出口（不保证对端收到） */
int dist_link_send(const uint8_t *buf, uint16_t len);

/* ============================ 接收 ============================ */

/* 喂入收到的字节。内部状态机切出完整帧后立刻调 dist_on_frame()。
 *
 * @param  buf  收到的字节（可为任意长度，可以是半个帧）
 * @param  len  字节数
 * @return 本次喂入后完成的帧数（0 = 还没凑够一帧）
 * @isr  **默认禁止**。虽然本函数自身只做表更新与回调派发，但 dist_on_frame
 *       的处理路径会走到"收到触发 → 回发帧"（dist_sched_trigger → 链路出口），
 *       而链路出口（USART 写、socket send）是阻塞的。若真的要在 ISR 里收帧，
 *       必须保证没有任何已注册的触发回调会发帧 —— 这条约束没法在这里检查，
 *       所以默认按禁止标注，需要 ISR 收帧时由集成方自行证明。 */
uint16_t dist_link_feed(const uint8_t *buf, uint16_t len);

/* 周期性维护（建议 1 ms 一次，与喂字节同一个循环里）。
 *
 * 时间由调用方给，不在这里调 osal_time —— 这样单测能用假时间精确复现
 * "半帧卡住 100 ms"这种场景，不必真的 sleep。
 *
 * 做两件事：
 *   ① 半帧超时强制复位（见 DIST_LINK_PARTIAL_TIMEOUT_MS）
 *   ② 记录最后一次成功收帧的时刻（供 dist_link_up 判断）
 *
 * @param  now_ms 单调递增的毫秒时间（可回绕，内部只用差值） */
void dist_link_tick(uint32_t now_ms);

/* 链路是否"近期有过收帧"。超过 DIST_LINK_RX_TIMEOUT_MS 没收到就返回 0。
 * 注意这是**单向**判据：只说明"对端有东西过来"，不说明"我们发得出去"。
 * 两个方向都要判时，上层应同时看 tx 是否成功（dist_sched_trigger 的返回值）。 */
int dist_link_up(uint32_t now_ms);

/* 半帧超时被强制复位的次数（诊断：持续增长说明波特率不匹配或对端在发垃圾） */
uint32_t dist_link_partial_timeouts(void);

/* ============================ 诊断 ============================ */

uint32_t dist_link_rx_frames(void);     /* 成功还原的帧数 */
uint32_t dist_link_rx_dropped(void);    /* CRC 错 / 长度非法而丢弃的次数 */
uint32_t dist_link_tx_frames(void);     /* 发出去了多少帧 */
/* 清空接收状态机与计数（仅单测） */
void dist_link_reset(void);

/* 单帧封包（供单测与需要自己组包的地方复用）
 * @post 返回写入字节数；cap 不足返回负错误码 */
int dist_link_pack(const uint8_t *payload, uint16_t len, uint8_t *buf, uint16_t cap);

#ifdef __cplusplus
}
#endif

#endif /* DIST_LINK_H */
