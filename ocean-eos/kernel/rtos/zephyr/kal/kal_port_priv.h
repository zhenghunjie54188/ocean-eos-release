/*
 * kal_port_priv.h —— zephyr 端口的内部公共件（私有，不对外）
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
 * osal_port.c —— Zephyr 端口（v3.7-LTS / v4.x）
 *
 * 这是第三个宿主：native（pthread）→ Zephyr（native_sim/native/64）。
 * 目标很明确——用**同一份** tests/osal_conformance/test_osal.c 跑通，
 * 证明 OSAL 的抽象没有偷偷依赖某个 OS 的语义。
 *
 * ── 与另外两个端口的差异（必须显式声明，否则会出现
 *    "native 跑得好、上板死锁"这类问题）──
 *
 *   1. 优先级方向相反。OSAL：0 最低、数值越大越高；Zephyr：数值越小越高。
 *      映射 z = (OSAL_PRIO_MAX-1) - osal。OSAL_PRIO_MAX=16 要求
 *      CONFIG_NUM_PREEMPT_PRIORITIES >= 16，prj.conf 已设。
 *   2. 栈是**真用**调用者给的内存（native 是假用，pthread 自己分配）。
 *      64 KB 的 mem_stack_t 会真的被 k_thread 拿来跑，所以 T2 的栈水位
 *      在这里是实测值，不是回读的请求值。
 *   3. ISR：真有中断上下文。osal_caps() 置 OSAL_CAP_ISR_API，
 *      *_from_isr 走 ISR 安全路径（k_sem_give / irq_lock）。
 *   4. 时间粒度 = tick（native_sim 默认 100 Hz，即 10 ms）。
 *      osal_time_us 是 k_uptime_get()*1000，不做微秒级承诺；
 *      需要微秒级延时用 hdf_udelay（与 FreeRTOS 端口同一口径）。
 *   5. osal_thread_self 返回 NULL：osal_thread_t 是调用者内存里的控制块，
 *      k_current_get() 无法反查（native/FreeRTOS 端口同样如此）。
 *
 * ── 依赖的 Kconfig（缺了会链接失败，不是运行期才炸）──
 *   CONFIG_NUM_PREEMPT_PRIORITIES >= 16   priority 映射值域
 *   CONFIG_THREAD_NAME=y                  k_thread_name_set
 *   CONFIG_THREAD_STACK_INFO=y            osal_thread_stat（缺则返回 NOSYS）
 *   CONFIG_INIT_STACKS=y                  栈水位才有意义（否则填 0xAA 的填充不存在）
 *
 * ── 实现要点 ──
 *   - 事件用「irq_lock 保护位图 + k_sem 做变更通知」，不引入 k_condvar：
 *     condvar 需要额外 Kconfig，而 set_from_isr 又要能在中断里改位图。
 *   - 队列用 k_msgq（v3.7.1 的 init/put/get 只做 memcpy，对 msg_size 无对齐要求，
 *     这点已对照 kernel/msg_q.c 核实，不额外加约束）。
 *   - 内存池用 k_mem_slab；block_size 向上取 8 的倍数 —— mem_slab 的
 *     create_free_list() 明确要求 block_size 与 buffer 都按 sizeof(void*) 对齐。
 *   - 线程存活状态自己记：T1 在**线程已退出后**调 prio_set，
 *     直接 k_thread_priority_set 一个已终止的线程在 Zephyr 上不安全。
 */

#ifndef KAL_PORT_PRIV_H
#define KAL_PORT_PRIV_H

/* 守卫是必须的：freertos_posix 的薄壳会把 5 个 TU 的 .c 拉进同一个翻译单元，
   每个 .c 都 include 本头；没有守卫时这些 static inline 会被重复定义（实测报
   redefinition of port_name_copy / us_to_ticks / ipsr_read）。 */

#include "kal.h"

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/irq.h>   /* irq_lock / irq_unlock 不保证被 kernel.h 带进来 */

#define NAME_LEN 16

/* ─────────────────────────── 工具 ─────────────────────────── */

/* ─────────────────────────── 跨域 helper ───────────────────────────
 * 定义在 kal_util.c（全仓唯一一份），这里只有原型。
 */
void        name_copy(char *dst, const char *src);
k_timeout_t us_to_timeout(uint64_t us);
int         to_z_prio(uint8_t prio);

#endif /* KAL_PORT_PRIV_H */
