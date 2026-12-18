/**
 * @file hdf_util.h
 * @brief 框架内部小工具（无 OS 依赖、无分配）
 * @ingroup group_driver_fw
 */

/*
 * hdf_util.h —— 框架内部小工具（无 OS 依赖、无分配）
 *
 * 对应提案 §4.2 "framework/utils：链表 / 字符串 / 环形缓冲"。
 * 这里只放**已经有用例、将来有明确调用方**的两件：环形缓冲与有界字符串拷贝。
 * 链表没有放进来 —— 现在的注册表都是静态数组 + 线性扫描（容量 ≤32），
 * 引入链表只会把"槽位固定"的优点换掉，而收益要等到设备数上百才有。
 */

#ifndef HDF_UTIL_H
#define HDF_UTIL_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ─────────── 环形缓冲（单生产者/单消费者，固定容量，零分配）───────────
 *
 * 用途：驱动层要记"最近 N 次事务"而不想每次 malloc 的地方（事件环、trace、mock 日志）。
 * 语义选择写死在这里，避免各调用方各解释一遍：
 *   - 满时覆盖最旧（"最近发生了什么"比"最早"有用）
 *   - push 永不失败；pop 没有数据返回 0
 *   - item_size 与 capacity 都在 init 时定死，之后不变
 */
typedef struct {
    uint8_t *buf;
    uint32_t item_size;
    uint32_t capacity;
    uint32_t head;      /* 下一个写位置 */
    uint32_t count;     /* 当前有效条数 */
    uint32_t dropped;   /* 被覆盖掉的条数（用于判断"漏了多少"） */
} hdf_ringbuf_t;

/* buf 由调用方提供（静态数组）；capacity 会向下取到 2 的幂以便用位运算取模 */
int      hdf_rb_init(hdf_ringbuf_t *rb, void *buf, uint32_t item_size, uint32_t capacity);
int      hdf_rb_push(hdf_ringbuf_t *rb, const void *item);
/* idx 0 = 最旧；越界/空返回 0 */
int      hdf_rb_at(const hdf_ringbuf_t *rb, uint32_t idx, void *out);
uint32_t hdf_rb_count(const hdf_ringbuf_t *rb);
uint32_t hdf_rb_dropped(const hdf_ringbuf_t *rb);
void     hdf_rb_reset(hdf_ringbuf_t *rb);

/* ─────────── 有界字符串 ─────────── */

/* 总是 0 结尾；返回写入长度（不含结尾 0）。src 为 NULL 时写空串。 */
size_t hdf_strlcpy(char *dst, const char *src, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* HDF_UTIL_H */
