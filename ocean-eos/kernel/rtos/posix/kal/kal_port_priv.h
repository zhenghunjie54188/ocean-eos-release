/*
 * kal_port_priv.h —— posix 端口的内部公共件（私有，不对外）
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
 * osal_port.c —— native 端口（Linux + pthread）
 *
 * 用途：在 PC 上跑逻辑层与器件驱动（配 mock 总线），不依赖板子。
 * 它是"第二个 OS"，用来证明同一份上层代码可以跨 OS 不改。
 *
 * ── 与 FreeRTOS 端口的已知差异（必须显式声明，否则会出现
 *    "native 跑得好、上板死锁" 这类问题）──
 *
 *   1. 优先级：native 用 SCHED_OTHER，优先级不生效。osal_caps() 不置
 *      OSAL_CAP_PRIO，osal_thread_prio_set 只记录不改调度。
 *   2. 栈：pthread 自己管理栈内存。osal_thread_create_static 的
 *      stack_mem 参数被忽略，只校验非空与对齐；控制块仍放在 tcb_mem。
 *      真实静态分配语义由 FreeRTOS 端口负责。
 *   3. ISR：PC 上没有中断上下文。osal_caps() 不置 OSAL_CAP_ISR_API，
 *      *_from_isr 等价于普通版本，osal_in_isr() 恒返回 0。
 *   4. 时间：osal_time_us 用 CLOCK_MONOTONIC，精度远高于板子，不要拿它
 *      的抖动去判断板上实时性。
 *
 * ── 实现要点 ──
 *   - 所有等待用 pthread_cond_t + CLOCK_MONOTONIC，避免系统时间被改导致超时错乱
 *   - 互斥量用 PTHREAD_PRIO_INHERIT（Linux 上真的有效），带超时用
 *     pthread_mutex_timedlock（基于 CLOCK_REALTIME，故需换算）
 *   - 临界区用递归互斥，支持 C9 要求的 LIFO 嵌套
 *   - 信号量/事件/队列/内存池都基于 cond + 显式状态，不依赖 sem_t 的时钟语义
 */

#if !defined(__linux__) && !defined(__unix__)
#error "native 端口仅支持 POSIX（Linux/macOS）。Windows 请用 WSL 或虚拟机。"
#endif

#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#ifndef KAL_PORT_PRIV_H
#define KAL_PORT_PRIV_H

/* 守卫是必须的：freertos_posix 的薄壳会把 5 个 TU 的 .c 拉进同一个翻译单元，
   每个 .c 都 include 本头；没有守卫时这些 static inline 会被重复定义（实测报
   redefinition of port_name_copy / us_to_ticks / ipsr_read）。 */

#include "kal.h"

#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ─────────────────────────── 工具 ─────────────────────────── */

#define NAME_LEN 16

/* PTHREAD_STACK_MIN 定义在 <limits.h>，个别 libc 未暴露时给保守下界 */
#ifndef PTHREAD_STACK_MIN
#define PTHREAD_STACK_MIN 16384
#endif

#define PORT_NAME_COPY(dst, src)                                       \
    do {                                                               \
        if ((src) != NULL) {                                           \
            strncpy((dst), (src), NAME_LEN - 1);                       \
            (dst)[NAME_LEN - 1] = '\0';                                \
        } else {                                                       \
            (dst)[0] = '\0';                                           \
        }                                                              \
    } while (0)

/* ─────────────────────────── 跨域 helper ───────────────────────────
 * 定义在 kal_util.c（全仓唯一一份）。这里只放原型：
 * 拆成 5 个 TU 后，把 helper 写成 static inline 会让每个 TU 各留一份副本，
 * 或者在每个调用点各展开一次 —— 两种都会让"拆文件"变成"固件变大"。
 */
uint64_t now_us_mono(void);
void     abs_mono(uint64_t timeout_us, struct timespec *ts);
int      cond_init_mono(pthread_cond_t *c);
int      map_pthread(int rc, int on_timeout);

#endif /* KAL_PORT_PRIV_H */
