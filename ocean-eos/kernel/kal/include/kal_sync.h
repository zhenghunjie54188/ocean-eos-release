/**
 * @file kal_sync.h
 * @brief KAL 能力域：互斥量 / 信号量 / 事件 / 临界区 / 原子
 * @ingroup group_osal
 */

/*
 * kal_sync.h —— KAL 能力域：互斥量 / 信号量 / 事件 / 临界区 / 原子
 *
 * 约束：
 *   C3 超时单位 = 微秒（uint64_t）；0 = 不等待；OSAL_WAIT_FOREVER = 永久
 *   C5 ISR 中禁止阻塞，只能调用 *_from_isr 变体
 *   C9 临界区必须成对且不得跨越阻塞调用
 */

#ifndef KAL_SYNC_H
#define KAL_SYNC_H

#include <stdint.h>

#include "kal_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ 互斥量 ============================ */

typedef struct osal_mutex *osal_mutex_t;

/*
 * 语义（W1 收口，写进契约而不是各自注释里）：
 *   - **非递归**：同一线程在已持锁时再次 lock 是契约违反，行为未定义（会死锁）。
 *     需要可重入，用独立对象或用 osal_atomic_* / 临界区，别指望"锁自己"。
 *   - 优先级继承：posix 用 PTHREAD_PRIO_INHERIT，FreeRTOS 用互斥量原生 PI。
 *   - ISR：**禁止**在 ISR 使用（lock/unlock 在 ISR 调返回 OSAL_E_STATE）。
 */

/* ─────────── 静态分配需要多少内存 ───────────
 *
 * `*_create_static` 的 mem 由调用方提供，各 port 会把它强转成自己的结构体并 memset，
 * 所以 mem 必须 ≥ 这里给的值，且对齐到指针宽度。
 *
 * 为什么必须有这几个常量：V0.4 的契约里根本没写尺寸，调用方（log.c / hdf_bus.c）
 * 只好一律给 256 —— 那是运气，不是契约。同样的问题在驱动侧 OSAL 上已经咬过一次
 * （DRV_MUTEX_MEM_BYTES 原值 64 < FreeRTOS 后端实际需要的 88，按契约分配会越界写）。
 *
 * 值取 160：够覆盖目前的三种实现（FreeRTOS 的 StaticSemaphore_t 系 / pthread / Zephyr k_*），
 * 各 port 用 _Static_assert 自证装得下 —— 真超了是编译错误，不是运行期踩内存。
 */
#define OSAL_MUTEX_MEM_BYTES 160u
#define OSAL_SEM_MEM_BYTES   160u
#define OSAL_EVENT_MEM_BYTES 160u

/* @pre  out/name 非空；mem ≥ OSAL_MUTEX_MEM_BYTES 且对齐到指针宽度
 * @post 互斥量初始为解锁态，句柄写入 *out
 * @isr  禁止 */
int osal_mutex_create_static(osal_mutex_t *out, const char *name, void *mem);
#ifdef OSAL_ENABLE_DYNAMIC
/* @pre  同 create_static，内存改从 OS 堆分配
 * @post 同 create_static；堆不足返回 OSAL_E_NOMEM
 * @isr  禁止 */
int osal_mutex_create(osal_mutex_t *out, const char *name);
#endif
/* @pre  m 已创建且未删除；非 ISR 上下文（否则 OSAL_E_STATE）
 * @post 成功则持有锁；超时返回 OSAL_E_TIMEOUT（timeout=0 立即返回）
 * @isr  禁止（OSAL_E_STATE） */
int osal_mutex_lock(osal_mutex_t m, uint64_t timeout_us);
/* @pre  持有锁；@post 释放锁；@isr 禁止（OSAL_E_STATE） */
int osal_mutex_unlock(osal_mutex_t m);
/* @pre  无人再持锁；@post 句柄注销（静态内存由调用者持有）；@isr 禁止 */
int osal_mutex_delete(osal_mutex_t m);

/* ============================ 信号量 ============================ */

typedef struct osal_sem *osal_sem_t;

/* @pre  out/name 非空；mem ≥ OSAL_SEM_MEM_BYTES；initial ≤ max
 * @post 计数 = initial，上限 = max
 * @isr  禁止 */
int      osal_sem_create_static(osal_sem_t *out, const char *name,
                                uint32_t initial, uint32_t max, void *mem);
/* @pre  s 已创建；非 ISR；@post 计数 -1（0 则等待）；@isr 禁止（OSAL_E_PERM） */
int      osal_sem_wait(osal_sem_t s, uint64_t timeout_us);
/* @pre  s 已创建且计数未达 max
 * @post 计数 +1（超 max 返回 OSAL_E_BUSY）
 * @isr  禁止（ISR 用 _from_isr 变体） */
int      osal_sem_post(osal_sem_t s);
/* @pre  s 已创建；当前处于 ISR 上下文
 * @post 计数 +1（超 max 返回 OSAL_E_BUSY）；被唤醒的高优先级线程由 port 安排切换
 * @isr  允许（中断上下文专用） */
int      osal_sem_post_from_isr(osal_sem_t s);
/* @pre  s 有效
 * @post 返回当前计数
 * @isr  只读允许 */
uint32_t osal_sem_count(osal_sem_t s);

/* ============================ 事件 ============================ */

typedef struct osal_event *osal_event_t;

/* 事件位 0 保留（0 表示超时无事件），可用位为 bit1..bit31 */
/* @pre  out/name 非空；mem ≥ OSAL_EVENT_MEM_BYTES
 * @post 事件组初始为全清，句柄写入 *out
 * @isr  禁止 */
int      osal_event_create_static(osal_event_t *out, const char *name, void *mem);
/* @pre  e 有效；bits 只含 bit1..bit31（bit0 被屏蔽）
 * @post 指定位置位，等待方被唤醒
 * @isr  禁止（用 _from_isr 变体） */
int      osal_event_set(osal_event_t e, uint32_t bits);
/* @pre  e 有效；@post 指定位由 ISR 置位；@isr 允许（中断上下文专用） */
int      osal_event_set_from_isr(osal_event_t e, uint32_t bits);
/* @pre  e 有效；@post 指定位清零
 * @isr  禁止 */
int      osal_event_clear(osal_event_t e, uint32_t bits);
/* 返回满足的位掩码；超时返回 0。wait_all!=0 时需全部满足。
 * @pre  e 有效；mask 只含 bit1..bit31；非 ISR
 * @post 返回满足的位（可能含未请求的位）；clear_on_exit 时消费掉这些位
 * @isr  禁止（会阻塞） */
uint32_t osal_event_wait(osal_event_t e, uint32_t mask, uint8_t clear_on_exit,
                         uint8_t wait_all, uint64_t timeout_us);

/* ============================ 临界区与原子操作 ============================ */

typedef uint32_t osal_crit_key_t;

/* @pre  无；@post 返回一个仅供 osal_crit_exit 配对用的 key；允许嵌套，LIFO
 * @isr  禁止 —— FreeRTOS 的 vPortEnterCritical 里有
 *       configASSERT( ( INT_CTRL & VECTACTIVE ) == 0 )，在中断上下文中调用
 *       会直接断言失败（表现为启动后静默停机）。
 *       ISR 内保护共享数据请改用 osal_atomic_* 或 arch_irq_save/arch_irq_restore。
 *       注：早先此处写的是「@isr 允许」，与实现不符 —— V0.6 的 T14 ARM 侧实证
 *       第一次在真 ISR 里调用它时暴露，已按「文档服从实现」修正。 */
osal_crit_key_t osal_crit_enter(void);      /* 必须保存返回值，且 LIFO 配对 */
/* @pre  key 必须是同层 enter 的返回值，且配对（不得跳层/乱序）
 * @post 中断状态恢复为进入前的值（具体语义由各 RTOS 实现决定，调用方不得解释 key）
 * @isr  禁止（同 osal_crit_enter） */
void            osal_crit_exit(osal_crit_key_t key);
/* @pre  无（任何上下文都能判断）
 * @post 返回 1 表示当前处于 ISR 上下文
 * @isr  允许 */
uint8_t         osal_in_isr(void);

/*
 * 原子操作：锁无关、可 ISR 调用（FreeRTOS 用 __atomic_* 编译器内建）。
 * 用途：KAL 内部的引用计数、跨线程/ISR 的计数器。**不得跨越阻塞调用**。
 * 返回均为**操作后的新值**（cas 返回 compare 后的旧值，等于 expect 表示成功）。
 */
/* @pre  p 指向对齐到 32 位的可写内存
 * @post 返回**操作后的新值**（inc/dec/or/and）
 * @isr  允许（锁无关） */
uint32_t osal_atomic_inc(volatile uint32_t *p);
/* @pre  p 对齐；@post 返回操作后的新值；@isr 允许 */
uint32_t osal_atomic_dec(volatile uint32_t *p);
/* @pre  p 对齐；@post 返回按位或后的新值；@isr 允许 */
uint32_t osal_atomic_or(volatile uint32_t *p, uint32_t v);
/* @pre  p 对齐；@post 返回按位与后的新值；@isr 允许 */
uint32_t osal_atomic_and(volatile uint32_t *p, uint32_t v);
/* @pre  p 对齐；@post 返回**比较前的旧值**，等于 expect 表示交换成功
 * @isr  允许 */
uint32_t osal_atomic_cas(volatile uint32_t *p, uint32_t expect, uint32_t desired);

#ifdef __cplusplus
}
#endif

#endif /* KAL_SYNC_H */
