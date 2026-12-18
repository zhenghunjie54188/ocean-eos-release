/**
 * @file fnd_task.h
 * @brief 统一线程预算（04 §4.2.5）
 * @ingroup group_fnd_core
 */

/*
 * fnd_task.h —— 统一线程预算（04 §4.2.5）
 *
 * 组件与 Ability 一律不许自己 osal_thread_create：栈是最容易失控的资源，
 * 20 个组件各起一个线程，RAM 立刻爆掉，且优先级无法全局调度。
 *
 * 集中后的三个收益：
 *   1. 初始化结束可统计总栈量，超预算直接断言（而不是运行三个月后溢出）
 *   2. 按 owner 输出"每个组件占多少栈"，定位 RAM 大户
 *   3. Zephyr 的栈池分档只需在这里适配一次
 */

#ifndef FND_TASK_H
#define FND_TASK_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 常驻线程上限。超过说明任务划分有问题，应改用工作队列 + 事件驱动。
 *
 * 从 8 调到 6 的依据（实测，不是拍脑袋）：
 *   8 × 4 KB = 32 KB 的池子把整机 RAM 推到 45.9 KB，超出立项报告的 40 KB 目标。
 *   当前实际只用 2 个（事件线程 + log 输出线程），6 个仍留 4 个余量。
 *   改完后 RAM ≈ 37.6 KB。
 */
#ifndef FND_TASK_MAX
#define FND_TASK_MAX        6      /* V0.9 三性：编译期可覆盖（默认值 = V0.8 行为） */
#endif

/* 每个任务的栈从静态池里切，配额固定（省去动态分配与碎片）。
 *
 * 取值依据（不是拍的）：
 *   - 事件线程实测需要 4 KB 量级（队列 + 回调栈）
 *   - 器件/组件任务一般 2–3 KB
 *   - 8 × 4 KB = 32 KB，占 F407 的 128 KB SRAM 的 25%，留出余量给 kv/log 的缓冲
 *
 * 曾经写成 8192：8 × 8 KB = 64 KB，直接把 RAM 推到 60%，属"没人会注意"的资源浪费。
 * 下面的编译期检查就是防止再犯。
 */
#ifndef FND_TASK_STACK_QUOTA
#define FND_TASK_STACK_QUOTA 4096u  /* V0.9 三性：编译期可覆盖（默认值不变） */
#endif

/* 栈池总预算上限：超过就编译失败，而不是上板后才发现 RAM 不够 */
#ifndef FND_TASK_POOL_BUDGET
#define FND_TASK_POOL_BUDGET (24u * 1024u)
#endif

#if (FND_TASK_MAX * FND_TASK_STACK_QUOTA) > FND_TASK_POOL_BUDGET
#error "任务栈池超出预算：调小 FND_TASK_MAX 或 FND_TASK_STACK_QUOTA，或显式放宽 FND_TASK_POOL_BUDGET"
#endif
typedef struct {
    const char *name;
    void      (*fn)(void *);
    void      *arg;
    uint32_t   stack_bytes;   /* 0 = 默认配额；超过 FND_TASK_STACK_QUOTA 返回 FND_E_INVAL（D-1：不截断） */
    uint8_t    prio;
    const char *owner;        /* 组件名，用于统计与配额 */
} fnd_task_cfg_t;

/** @brief 创建常驻任务；成功 0
 *  @pre   cfg/cfg->fn 非空；prio < OSAL_PRIO_MAX；
 *         stack_bytes 为 0 或 <= FND_TASK_STACK_QUOTA
 *  @post  成功占用一个静态槽位并启动；超配额返回 FND_E_INVAL（不静默截断）；槽满返回 FND_E_FULL
 *  @isr   禁止 */
int fnd_task_spawn(const fnd_task_cfg_t *cfg);

/** @brief 单个常驻任务的诊断快照（D-12 栈水位） */
typedef struct {
    const char *name;             /* 任务名（静态字符串） */
    const char *owner;            /* 创建者名（可为 NULL） */
    uint32_t    stack_bytes;      /* 实际分配的栈字节数 */
    uint32_t    stack_free_min;   /* 运行期最小剩余栈（字节）；measured=0 时无意义 */
    uint8_t     measured;         /* 1 = 端口支持栈水位；0 = 不支持（如 native/posix） */
} fnd_task_stat_t;

/** @brief 取第 idx 个常驻任务的状态（按槽位顺序，跳过空槽）
 *  @pre   out 非 NULL
 *  @post  成功写入快照并返回 FND_OK；idx 越界返回 FND_E_NOOPS
 *  @isr   禁止（部分端口内部取临界区） */
int fnd_task_get_stat(uint32_t idx, fnd_task_stat_t *out);

/** @brief 任务栈诊断 dump：每任务一行 `name owner stack free`
 *  @pre   buf 非 NULL 且 cap > 0
 *  @post  成功写入以 0 结尾文本并返回字节数（不含 0）；cap 不足返回 0，不写半截
 *  @isr   禁止 */
uint32_t fnd_task_dump(char *buf, size_t cap);

/** @brief 全部任务的栈总和（字节），用于预算检查 */
uint32_t fnd_task_stack_total(void);

/** @brief 当前常驻任务数 */
uint32_t fnd_task_count(void);

/** @brief 按 owner 统计占用的栈（找 RAM 大户用）；找不到返回 0 */
uint32_t fnd_task_stack_of_owner(const char *owner);

/** @brief 清空统计（不真正杀线程；仅单测用） */
void fnd_task_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_TASK_H */
