/*
 * kal_util.c —— freertos 端口的跨能力域 helper（唯一的一份）
 *
 * V0.5 拆成 5 个 TU 后，这些 helper 一度做成 static inline 塞在私有头里。
 * 那是错的：-Og 下每个 TU 会各留一份副本，改成 always_inline 又会在每个调用点
 * 各展开一次 —— 两种做法都会让"拆文件"变成"固件变大"。
 * 正解是只留一份：声明在 kal_port_priv.h，定义在这里，谁用谁调用。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

void port_name_copy(char *dst, const char *src)
{
    if (src == NULL) { dst[0] = '\0'; return; }
    strncpy(dst, src, PORT_NAME_LEN - 1);
    dst[PORT_NAME_LEN - 1] = '\0';
}

/* 微秒 → tick，向上取整：非零超时绝不能退化成"不等待" */
TickType_t us_to_ticks(uint64_t us)
{
    if (us == OSAL_WAIT_FOREVER) return portMAX_DELAY;
    if (us == 0) return 0;

    uint64_t ticks = (us * (uint64_t)configTICK_RATE_HZ + 999999ull) / 1000000ull;
    if (ticks == 0) ticks = 1;
    if (ticks > (uint64_t)portMAX_DELAY) ticks = portMAX_DELAY;
    return (TickType_t)ticks;
}

/* Cortex-M：IPSR != 0 即处于异常/中断上下文。不依赖 CMSIS 头文件。
 *
 * host 分支（V0.1 T1：freertos_posix）—— POSIX 端口没有异常/中断上下文，
 * 恒返回 0。这是本文件唯一的架构相关分支；后果是 T5（ISR 唤醒）在 host 上
 * 只能 SKIP（POSIX 端口未提供 vPortGenerateSimulatedInterrupt）。
 * 决策见 docs/proposals/V0.1.0.0-软件强化立项报告.md §16 D-T1。 */
#if defined(__arm__) || defined(__ARM_ARCH)
uint32_t ipsr_read(void)
{
    uint32_t v;
    __asm volatile ("MRS %0, ipsr" : "=r"(v));
    return v;
}
#else
uint32_t ipsr_read(void)
{
    return 0u;
}
#endif
