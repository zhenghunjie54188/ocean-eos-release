/**
 * @file trace.h
 * @brief 事件环（kernel/components/trace，对应 OH 的 trace 精简版）
 * @ingroup group_kernel
 */

/*
 * trace.h —— 事件环（kernel/components/trace，对应 OH 的 trace 精简版）
 *
 * 取舍（提案 §3 不目标）：只做 2 KB 事件环，不做上位机 trace。
 * 理由：完整 trace 需要时间戳同步、多核节流与上位机解析，成本远超收益；
 * 而"最近 128 条事件"已经能回答 90% 的"它死之前最后做了什么"。
 *
 * 2 KB = 128 条 × 16 B：固定、可裁、零 malloc。
 * 写入路径只进临界区、不格式化、不阻塞 —— 允许在 ISR 中调用。
 */

#ifndef EOS_TRACE_H
#define EOS_TRACE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef EOS_TRACE_RING_BYTES
#define EOS_TRACE_RING_BYTES 2048u     /* V0.9 三性：环大小编译期可覆盖（默认 2 KB） */
#endif

/* 16 B 定长记录：id(2) + flags(2) + a/b/c(4 each) = 16 */
typedef struct {
    uint16_t id;
    uint16_t flags;
    uint32_t a;
    uint32_t b;
    uint32_t c;
} eos_trace_rec_t;

#define EOS_TRACE_CAPACITY (EOS_TRACE_RING_BYTES / (uint32_t)sizeof(eos_trace_rec_t))

/* 实现用 (CAPACITY-1) 做环形掩码 → 环字节数必须 >=16、16 字节对齐，且条数为 2 的幂；
   否则索引碰撞 / 0 条时掩码下溢越界。C99 可用负长数组 typedef 做编译期强制。 */
typedef char eos_trace_ring_must_be_pow2[
    (EOS_TRACE_RING_BYTES >= 16u && (EOS_TRACE_RING_BYTES % 16u) == 0u &&
     EOS_TRACE_CAPACITY >= 1u &&
     (EOS_TRACE_CAPACITY & (EOS_TRACE_CAPACITY - 1u)) == 0u) ? 1 : -1];

/* 清空环与序号（仅初始化/单测用） */
void eos_trace_init(void);

/* 写一条事件；环满覆盖最旧（"最近发生了什么"比"最早发生了什么"有用） */
void eos_trace_put(uint16_t id, uint32_t a, uint32_t b, uint32_t c);

/* 累计写入条数（含已被覆盖的），用于判断是否有事件丢失 */
uint32_t eos_trace_written(void);

/* 按"从最旧开始"的序号取一条：1 = 取到，0 = 没有这条（越界或空环）。
 * 未命中返回 0 而不是错误码：调用方从 0 开始遍历时，"没有更多"是正常终止。 */
uint32_t eos_trace_available(void);
int      eos_trace_read(uint32_t idx_from_oldest, eos_trace_rec_t *out);

#ifdef __cplusplus
}
#endif

#endif /* EOS_TRACE_H */
