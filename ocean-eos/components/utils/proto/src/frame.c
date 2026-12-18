/*
 * frame.c —— 帧编解码（流式）
 *
 * 编解码的关键不是"正常情况对"，而是**异常情况如何收敛**：
 *   - 拆包（半帧）：告诉调用方"还差多少"，而不是报错
 *   - 粘包：一次只解一帧，返回消费长度，调用方循环
 *   - 垃圾前导：丢弃到下一个 0xAA 0x55
 *   - 长度非法/CRC 错：跳过一个字节重新同步（不能整块丢弃，
 *     否则坏帧后面紧跟的好帧会被一起扔掉）
 *
 * 这套语义是照着真实串口设备的行为定的：现场 90% 的"解析不出来"
 * 都是因为这几种情况没处理好，而不是算法错。
 */

#include <stddef.h>

#include "proto.h"
#include "samgr.h"

/* ── 服务总线（V0.6 W6）──────────────────────────────────────── */
static const proto_svc_t g_proto_svc = {
    .frame_decode = proto_frame_decode,
    .crc16        = proto_crc16_ccitt,
};

static uint8_t g_proto_svc_inited;

int proto_init(void);

static int proto_svc_on_start(void *ctx)
{
    (void)ctx;
    if (g_proto_svc_inited) return FND_OK;
    if (proto_init() != PROTO_OK) return FND_E_STATE;
    g_proto_svc_inited = 1u;
    return FND_OK;
}

static const samgr_ops_t g_proto_svc_ops = { proto_svc_on_start, NULL, NULL };

static const samgr_sa_desc_t g_proto_svc_desc = {
    .id         = SA_ID_PROTO,
    .name       = "proto",
    .iface_type = PROTO_SVC_IFACE,
    .stage      = (uint8_t)SAMGR_STAGE_READY,
    .flags      = (uint8_t)SA_F_AUTO,   /* V0.9 D-7：迁 AUTO 编排 */
    .ops        = &g_proto_svc_ops,
    .iface      = &g_proto_svc,
};

int proto_register(void)
{
    int rc = samgr_register(&g_proto_svc_desc);
    return (rc == FND_OK || rc == FND_E_STATE) ? FND_OK : rc;
}

int proto_init(void)
{
    /* 无硬件初始化；直接调用路径保持“init 后即 READY”（register_ready，不遍历 deps） */
    g_proto_svc_inited = 1u;
    (void)samgr_register_ready(&g_proto_svc_desc);
    return PROTO_OK;
}

#define HEAD_LEN 4u                     /* 0xAA 0x55 len_lo len_hi */
#define CRC_LEN  2u

static uint16_t rd_u16le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void wr_u16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

size_t proto_frame_encode(const proto_frame_t *f, uint8_t *out, size_t out_len)
{
    if (f == NULL || out == NULL) return 0;
    if (f->len > PROTO_FRAME_MAX_PAYLOAD) return 0;

    size_t need = PROTO_FRAME_OVERHEAD + (size_t)f->len;
    if (out_len < need) return 0;

    out[0] = PROTO_FRAME_HEAD0;
    out[1] = PROTO_FRAME_HEAD1;
    wr_u16le(&out[2], f->len);

    for (uint16_t i = 0; i < f->len; i++) out[HEAD_LEN + i] = f->payload[i];

    uint16_t crc = proto_crc16_ccitt(f->payload, f->len);
    wr_u16le(&out[HEAD_LEN + f->len], crc);

    return need;
}

int proto_frame_decode(const uint8_t *buf, size_t len, proto_frame_t *out, size_t *consumed)
{
    if (buf == NULL || out == NULL || consumed == NULL) return PROTO_E_ARG;

    *consumed = 0;

    /* 1. 找帧头；找不到就把 (len-1) 当垃圾丢掉，保留最后一个字节
          （它可能是下一帧的 0xAA） */
    size_t i = 0;
    while (i + 1u < len) {
        if (buf[i] == PROTO_FRAME_HEAD0 && buf[i + 1u] == PROTO_FRAME_HEAD1) break;
        i++;
    }
    if (i + 1u >= len) {
        if (len > 0) *consumed = len - 1u;
        return PROTO_E_AGAIN;
    }
    if (i > 0) {
        *consumed = i;                  /* 先让调用方丢掉前导垃圾 */
        return PROTO_E_AGAIN;
    }

    /* 2. 头部完整？ */
    if (len < HEAD_LEN) return PROTO_E_AGAIN;

    uint16_t plen = rd_u16le(&buf[2]);
    if (plen > PROTO_FRAME_MAX_PAYLOAD) {
        *consumed = 2u;                 /* 长度不可信：跳过帧头重新同步 */
        return PROTO_E_LEN;
    }

    /* 3. 整帧到齐？ */
    size_t need = HEAD_LEN + (size_t)plen + CRC_LEN;
    if (len < need) return PROTO_E_AGAIN;

    /* 4. 校验 */
    uint16_t want = rd_u16le(&buf[HEAD_LEN + plen]);
    uint16_t got  = proto_crc16_ccitt(&buf[HEAD_LEN], plen);

    if (want != got) {
        *consumed = 2u;                 /* 只丢帧头，保留后面可能的好帧 */
        return PROTO_E_CRC;
    }

    out->len = plen;
    for (uint16_t k = 0; k < plen; k++) out->payload[k] = buf[HEAD_LEN + k];

    *consumed = need;
    return PROTO_OK;
}
