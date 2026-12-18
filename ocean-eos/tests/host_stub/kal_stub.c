/*
 * kal_stub.c —— 逻辑层自检用的最小 KAL 桩（**不是 port，禁止进固件**）
 *
 * 为什么存在：
 *   纯逻辑模块（ext/ utils/ support/ framework 的配置校验）只用到 KAL 的
 *   两三个原语（临界区、时间、睡眠）。把它们的用例绑在"必须有 POSIX 主机或
 *   真实 RTOS"上，代价是：Windows 开发机与任意 CI 都跑不了，缺陷只能等上板暴露。
 *   V0.5 打磨期就是靠这个桩当场抓出 3 个真问题（trace 读语义、cpup 记账顺序、
 *   cpup 契约与实现不一致）。
 *
 * 边界（写死在这里，别扩大）：
 *   1. 只实现"无状态就行"的原语；任何涉及线程/同步/队列的能力**故意不实现** ——
 *      缺符号是提醒"这个用例不该跑在这里"，而不是让人补一个假实现
 *   2. 绝不参与 eos_kernel / eos_driver 的构建（CMake 里没有它）
 *   3. 语义仅供自检：不是 port 一致性验证，那件事只有 tests/osal_conformance 能做
 */

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "kal.h"

static uint32_t g_crit_depth;
static uint64_t g_tick_ms;

osal_crit_key_t osal_crit_enter(void) { return ++g_crit_depth; }
void            osal_crit_exit(osal_crit_key_t key) { (void)key; if (g_crit_depth > 0u) g_crit_depth--; }

/* 主机上没有中断上下文：恒 0，与 rtos/posix 的判断一致（不假装有 ISR） */
uint8_t osal_in_isr(void) { return 0u; }

/* 单调滴答：每次读都前进 1 ms，保证"时间在走"这件事对逻辑可见 */
uint64_t osal_time_ms(void) { return ++g_tick_ms; }
uint64_t osal_time_us(void) { return (++g_tick_ms) * 1000ull; }
uint64_t osal_tick_count(void) { return g_tick_ms; }

int osal_thread_sleep_us(uint64_t us, uint64_t *actual_us)
{
    struct timespec ts;
    ts.tv_sec  = (time_t)(us / 1000000ull);
    ts.tv_nsec = (long)((us % 1000000ull) * 1000ull);
    (void)nanosleep(&ts, NULL);
    if (actual_us != NULL) *actual_us = us;
    return 0;
}
