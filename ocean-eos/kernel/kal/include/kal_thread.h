/**
 * @file kal_thread.h
 * @brief KAL 能力域：线程
 * @ingroup group_osal
 */

/*
 * kal_thread.h —— KAL 能力域：线程
 *
 * 约束（违反任一将破坏跨 OS 可移植性）：
 *   C1 优先级 0 = 最低，数值越大越高，范围 [0, OSAL_PRIO_MAX)
 *   C2 栈大小单位 = 字节
 *   C4 线程函数不得 return（port 内部有守卫）
 *   C7 默认静态分配；动态创建需定义 OSAL_ENABLE_DYNAMIC
 *   C10 全部返回 int：0 成功，负值错误码
 */

#ifndef KAL_THREAD_H
#define KAL_THREAD_H

#include <stdint.h>
#include <stddef.h>

#include "kal_caps.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OSAL_WAIT_FOREVER    UINT64_MAX

#define OSAL_THREAD_F_FPU          (1u << 0)  /* 需要 FPU 上下文 */
#define OSAL_THREAD_F_PRIV         (1u << 1)  /* 特权级（Zephyr userspace 相关） */
#define OSAL_THREAD_F_NO_TIMESLICE (1u << 2)  /* 同优先级不轮转 */

typedef struct osal_thread *osal_thread_t;
typedef void (*osal_thread_fn_t)(void *arg);

typedef struct {
    const char      *name;
    osal_thread_fn_t fn;
    void            *arg;
    uint32_t         stack_bytes;   /* C2 */
    uint8_t          prio;          /* C1 */
    uint8_t          flags;         /* OSAL_THREAD_F_* */
} osal_thread_cfg_t;

typedef struct {
    uint32_t cpu_pct_x100;
    uint32_t stack_free_min;        /* 字节 */
    uint32_t ctx_switch_cnt;
} osal_thread_stat_t;

/* @pre  out/cfg 非空；cfg->stack_bytes ≥ OSAL_STACK_MIN；stack_mem/tcb_mem 对齐到指针宽度
 *       且足够装下 port 的内部结构（不足是编译期 _Static_assert 或运行期 HDF_E_NOMEM）
 * @post 线程处于 READY，尚未开始调度；句柄写入 *out
 * @isr  禁止（触碰调度器内部数据结构） */
int           osal_thread_create_static(osal_thread_t *out, const osal_thread_cfg_t *cfg,
                                        void *stack_mem, void *tcb_mem);
#ifdef OSAL_ENABLE_DYNAMIC
/* @pre  out/cfg 非空；内存从 OS 堆分配（要求堆已初始化且够用）
 * @post 同 create_static；堆不足返回 OSAL_E_NOMEM
 * @isr  禁止（动态分配不可在 ISR 做） */
int           osal_thread_create(osal_thread_t *out, const osal_thread_cfg_t *cfg);
#endif
/* @pre  线程不再运行（由所有者删除）；@post 同步回收 TCB/栈
 * @isr  禁止 */
int           osal_thread_delete(osal_thread_t t);
/* @pre  t 有效且非当前线程（挂起自己会死锁）；@post 目标不再被调度
 * @isr  禁止 */
int           osal_thread_suspend(osal_thread_t t);
/* @pre  t 处于 suspend 态；@post 目标重新进入 READY
 * @isr  禁止 */
int           osal_thread_resume(osal_thread_t t);
/* @pre  调度器已启动（否则 equal-prio 轮转无意义）
 * @post 当前线程让出 CPU（同优先级轮转或不轮转由 OSAL_THREAD_F_NO_TIMESLICE 决定）
 * @isr  禁止（ISR 里没有"当前线程"可让） */
int           osal_thread_yield(void);
/* @pre  us 任意（0 表示不等待）；
 * @post 睡眠 >= us（实际值由 actual_us 回读）；us=0 直接返回（不 yield）
 * @isr  禁止 */
int           osal_thread_sleep_us(uint64_t us, uint64_t *actual_us);
/* @pre  t 有效；@post 返回当前优先级（数值越大越高，C1）
 * @isr  只读，允许（唯一可在 ISR 调用的线程查询） */
uint8_t       osal_thread_prio_get(osal_thread_t t);
/* @pre  prio < OSAL_PRIO_MAX；@post 优先级生效
 * @isr  禁止 */
int           osal_thread_prio_set(osal_thread_t t, uint8_t prio);
/* @pre  在目标线程自身上下文调用
 * @post 当前线程终止，不再返回（C4：线程函数不得 return）
 * @isr  禁止 */
void          osal_thread_exit(void);
/* @pre  无
 * @post 返回当前线程句柄；ISR 中返回被中断的线程
 * @isr  只读，允许 */
osal_thread_t osal_thread_self(void);
/* @pre  t 有效；@post 返回线程名字（静态字符串，不拷贝）
 * @isr  只读，允许 */
const char   *osal_thread_name(osal_thread_t t);
/* @pre  t/out 非空；@post 填充用量统计；@isr 禁止（部分 port 需临界区）
 *        可返回 OSAL_E_NOSYS：posix 无栈水位统计 */
int           osal_thread_stat(osal_thread_t t, osal_thread_stat_t *out);  /* 可返回 NOSYS */

#ifdef __cplusplus
}
#endif

#endif /* KAL_THREAD_H */
