/**
 * @file utils.h
 * @brief 内核子系统的通用支撑（对应 OH 的 utils/）
 * @ingroup group_kernel
 */

/*
 * utils.h —— 内核子系统的通用支撑（对应 OH 的 utils/）
 *
 * 只收"不依赖任何上层组件、任何 RTOS"的东西：错误码字符串、版本号、dump。
 * 判据很硬：能整体裁掉，且裁掉之后除诊断输出外行为不变。
 */

#ifndef EOS_UTILS_H
#define EOS_UTILS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 版本号单一来源（kernel/utils/version.c）。cap 建议 >= 16。 */
const char *eos_version_str(char *buf, unsigned cap);

/* hexdump：每行 16 B，前缀由调用方给（如 "fault"）。buf 为 NULL 时只打印长度。 */
void eos_hexdump(const char *tag, const void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* EOS_UTILS_H */
