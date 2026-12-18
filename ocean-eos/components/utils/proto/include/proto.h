/**
 * @file proto.h
 * @brief 帧封装与校验（组件：proto）
 * @ingroup group_comp_proto
 */

/*
 * proto.h —— 帧封装与校验（组件：proto）
 *
 * 契约（05 §5.1）：
 *   C1 有 bundle.json
 *   C2 只暴露本头文件
 *   C3 不 include 其他组件
 *   C4 不创建线程
 *
 * 本组件是**纯函数**：零 OS 依赖、零全局状态、零动态分配。
 * 因此它可以在任何宿主上单测，也天然线程安全（可重入）。
 */

#ifndef PROTO_H
#define PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROTO_OK        0
#define PROTO_E_AGAIN (-1)   /* 数据不足，需要更多字节（流式解析） */
#define PROTO_E_CRC   (-2)   /* 校验失败 */
#define PROTO_E_LEN   (-3)   /* 长度非法 */
#define PROTO_E_ARG   (-4)   /* 参数非法 */

/* ─────────── 校验 ─────────── */

/**
 * @brief      CRC-16/CCITT-FALSE
 * @param[in]  data  数据，可为 NULL（len 为 0 时）
 * @param[in]  len   字节数
 * @return     校验值；"123456789" 的期望值为 0x29B1
 * @note       纯函数，无状态；可重入
 */
uint16_t proto_crc16_ccitt(const void *data, size_t len);

/**
 * @brief      CRC-32/IEEE 802.3（反射，多项式 0xEDB88320）
 * @return     校验值；"123456789" 的期望值为 0xCBF43926
 */
uint32_t proto_crc32(const void *data, size_t len);

/* ─────────── 帧格式 ───────────
 *
 *   +------+------+--------+--------+--------+-----+
 *   | 0xAA | 0x55 | len_lo | len_hi | payload| crc |
 *   +------+------+--------+--------+--------+-----+
 *                      2 字节小端       len 字节   2 字节小端
 *
 *   CRC 只覆盖 payload，不覆盖头部与长度字段。
 *   理由：头部是固定常量，长度错了会先被长度检查拦住；
 *   把 CRC 放在 payload 上，能抓出"内容被改写但长度没变"这一类最常见的错。
 */

#define PROTO_FRAME_HEAD0 0xAAu
#define PROTO_FRAME_HEAD1 0x55u
#define PROTO_FRAME_OVERHEAD 6u          /* 2 头 + 2 长 + 2 CRC */

#ifndef PROTO_FRAME_MAX_PAYLOAD
#define PROTO_FRAME_MAX_PAYLOAD 64u
#endif

typedef struct {
    uint16_t len;
    uint8_t  payload[PROTO_FRAME_MAX_PAYLOAD];
} proto_frame_t;

/**
 * @brief      编码一帧
 * @param[in]  f        帧内容
 * @param[out] out      输出缓冲
 * @param[in]  out_len  缓冲容量
 * @return     写入的字节数；0 表示失败（容量不足或参数非法）
 */
size_t proto_frame_encode(const proto_frame_t *f, uint8_t *out, size_t out_len);

/**
 * @brief      从字节流里解析一帧（支持粘包/拆包）
 * @param[in]  buf       输入缓冲
 * @param[in]  len       可读字节数
 * @param[out] out       解析结果（仅 PROTO_OK 时有效）
 * @param[out] consumed  本次消费的字节数，**任何返回值都要看它**：
 *                       - PROTO_OK      = 整帧长度
 *                       - PROTO_E_AGAIN = 已丢弃的前导垃圾字节数（下次从这里继续）
 *                       - PROTO_E_CRC   = 2（跳过当前帧头，重新同步）
 *                       - PROTO_E_LEN   = 4（头与长度字段无效，跳过重新同步）
 * @return     PROTO_OK / PROTO_E_AGAIN / PROTO_E_CRC / PROTO_E_LEN / PROTO_E_ARG
 * @note       设计成"消费式"而不是"一次性"：串口数据天然是流，
 *             把所有非法情况都归一为"消费多少字节"，调用方逻辑才不会长歪。
 */
int proto_frame_decode(const uint8_t *buf, size_t len, proto_frame_t *out, size_t *consumed);

/* ── 服务总线（V0.6 W6）────────────────────────────────────────
 * proto 是纯函数组件，无状态、无 init 语义；为统一"组件登记到服务总线"，
 * 提供一个幂等的 proto_init()，只做登记（可重入，重复调用无副作用）。 */
#define PROTO_SVC_IFACE "proto"
typedef struct {
    int (*frame_decode)(const uint8_t *buf, size_t len, proto_frame_t *out, size_t *consumed);
    uint16_t (*crc16)(const void *data, size_t len);
} proto_svc_t;

/** @brief 服务登记（幂等）；纯函数组件本身无需状态初始化 */
int proto_init(void);

#ifdef __cplusplus
}
#endif

#endif /* PROTO_H */
