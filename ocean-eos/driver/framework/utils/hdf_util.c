/*
 * hdf_util.c —— 环形缓冲 + 有界字符串
 *
 * 为什么不用 memcpy 到"整条环形"：item 可能跨环尾。这里逐字节拷，
 * item_size 通常在 16–64 B，逐字节的代价可以忽略，换来的是没有边界分支遗漏。
 */

#include <string.h>

#include "hdf_util.h"

static uint32_t round_down_pow2(uint32_t v)
{
    uint32_t p = 1u;
    while ((p << 1) <= v) p <<= 1;
    return p;
}

int hdf_rb_init(hdf_ringbuf_t *rb, void *buf, uint32_t item_size, uint32_t capacity)
{
    if (rb == NULL || buf == NULL || item_size == 0u || capacity < 2u) return -1;

    rb->buf       = (uint8_t *)buf;
    rb->item_size = item_size;
    rb->capacity  = round_down_pow2(capacity);
    rb->head      = 0u;
    rb->count     = 0u;
    rb->dropped   = 0u;
    return 0;
}

int hdf_rb_push(hdf_ringbuf_t *rb, const void *item)
{
    if (rb == NULL || item == NULL || rb->buf == NULL) return -1;

    uint8_t *slot = rb->buf + (size_t)(rb->head & (rb->capacity - 1u)) * rb->item_size;
    const uint8_t *src = (const uint8_t *)item;
    for (uint32_t i = 0; i < rb->item_size; i++) slot[i] = src[i];

    rb->head = (rb->head + 1u) & (rb->capacity - 1u);
    if (rb->count < rb->capacity) rb->count++;
    else                          rb->dropped++;
    return 0;
}

int hdf_rb_at(const hdf_ringbuf_t *rb, uint32_t idx, void *out)
{
    if (rb == NULL || out == NULL || rb->buf == NULL) return 0;
    if (idx >= rb->count) return 0;

    /* 最旧一条 = head - count（加容量防下溢） */
    uint32_t oldest = (rb->head + rb->capacity - rb->count) & (rb->capacity - 1u);
    const uint8_t *slot = rb->buf + (size_t)((oldest + idx) & (rb->capacity - 1u)) * rb->item_size;
    uint8_t *dst = (uint8_t *)out;
    for (uint32_t i = 0; i < rb->item_size; i++) dst[i] = slot[i];
    return 1;
}

uint32_t hdf_rb_count(const hdf_ringbuf_t *rb)   { return (rb != NULL) ? rb->count : 0u; }
uint32_t hdf_rb_dropped(const hdf_ringbuf_t *rb) { return (rb != NULL) ? rb->dropped : 0u; }

void hdf_rb_reset(hdf_ringbuf_t *rb)
{
    if (rb == NULL) return;
    rb->head = 0u;
    rb->count = 0u;
    rb->dropped = 0u;
}

size_t hdf_strlcpy(char *dst, const char *src, size_t cap)
{
    if (dst == NULL || cap == 0u) return 0u;
    if (src == NULL) { dst[0] = '\0'; return 0u; }

    size_t i = 0;
    for (; i + 1u < cap && src[i] != '\0'; i++) dst[i] = src[i];
    dst[i] = '\0';
    return i;
}
