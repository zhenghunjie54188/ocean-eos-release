/*
 * kal_port_priv.h —— freertos 端口的内部公共件（私有，不对外）
 *
 * V0.5：KAL 实现按能力域拆成 5 个 .c（D-V5-25 落地）。本头只放「跨能力域」的东西：
 * 平台守卫、系统头、名字拷贝与超时换算这类纯函数 helper。
 * 它们一律 static inline 并强制内联 —— 每个 TU 各持一份，既不产生未用函数告警，
 * 也不必为三行工具函数建一个 .c。
 *
 * 不属于这里的：任何对象结构体与状态量。那些跟着使用它的能力域文件走，
 * 谁的状态谁负责清，避免"五个文件共享一个全局"这种最难查的耦合。
 */

/*
 * osal_port.c —— FreeRTOS 端口（V11.3.0 / Cortex-M）—— 第一部分：线程与同步
 *
 * 这是 OSAL 里唯一随 OS 变化的文件。它必须做到：
 *   1. 把 FreeRTOS 的 word 栈单位、tick 超时、名称指针语义全部翻译掉
 *   2. 不改 FreeRTOS 一行源码（验收项 A5：上游改动 0 个文件）
 *   3. 与 native 端口通过同一份 tests/osal_conformance/test_osal.c 的 10 项验收
 *
 * 与 native 端口的差异（必须显式声明，否则会出现"native 好、上板死"）：
 *   - 时间精度：osal_time_us 基于 tick（1 ms），不做微秒级承诺；
 *     微秒级延时请用 hdf_udelay（DWT），不走 OSAL。
 *   - osal_in_isr：读 IPSR，Cortex-M 通用做法，无需改内核。
 *   - 动态创建：configSUPPORT_DYNAMIC_ALLOCATION=0，全部静态。
 */

#ifndef KAL_PORT_PRIV_H
#define KAL_PORT_PRIV_H

/* 守卫是必须的：freertos_posix 的薄壳会把 5 个 TU 的 .c 拉进同一个翻译单元，
   每个 .c 都 include 本头；没有守卫时这些 static inline 会被重复定义（实测报
   redefinition of port_name_copy / us_to_ticks / ipsr_read）。 */

#include <stddef.h>
#include <string.h>

#include "kal.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include "queue.h"
#include "timers.h"
#include "event_groups.h"

#define PORT_NAME_LEN    16
#define PORT_MAX_THREADS 8

/* ─────────────────────────── 工具 ─────────────────────────── */

/* ─────────────────────────── 跨域 helper ───────────────────────────
 * 定义在 kal_util.c（全仓唯一一份）。这里只放原型：拆成 5 个 TU 后，
 * static inline 会每 TU 各留副本、always_inline 会在每个调用点展开，
 * 两种都让固件变大。只留一份实现才是正解。
 */
void       port_name_copy(char *dst, const char *src);
TickType_t us_to_ticks(uint64_t us);
uint32_t   ipsr_read(void);      /* host 分支恒返回 0，见 kal_util.c */

#endif /* KAL_PORT_PRIV_H */
