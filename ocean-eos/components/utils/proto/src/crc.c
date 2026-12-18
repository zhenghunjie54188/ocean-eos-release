/*
 * crc.c —— CRC-16/CCITT-FALSE 与 CRC-32/IEEE
 *
 * 用按位算法（非查表）：代码几十字节，速度对串口/网络场景绰绰有余。
 * 若将来瓶颈在 CRC 上（例如大块 Flash 校验），再换查表版并计入 Flash 预算。
 *
 * 两个标准值必须被测试钉住：
 *   "123456789" → CRC16 = 0x29B1，CRC32 = 0xCBF43926
 * 这是唯一能确认"实现没写反/没错位"的办法。
 */

#include <stddef.h>

#include "proto.h"

uint16_t proto_crc16_ccitt(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint16_t crc = 0xFFFFu;                 /* init */

    if (p == NULL) return crc;

    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)p[i] << 8);
        for (int b = 0; b < 8; b++) {
            if (crc & 0x8000u) crc = (uint16_t)((crc << 1) ^ 0x1021u);
            else               crc = (uint16_t)(crc << 1);
        }
    }
    return crc;                             /* xorout = 0，非反射 */
}

uint32_t proto_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;

    if (p == NULL) return 0;

    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1u) crc = (crc >> 1) ^ 0xEDB88320u;
            else          crc >>= 1;
        }
    }
    return crc ^ 0xFFFFFFFFu;               /* xorout */
}
