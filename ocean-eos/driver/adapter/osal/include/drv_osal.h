/**
 * @file drv_osal.h
 * @brief 驱动侧 OSAL（驱动子系统唯一的 OS 入口）
 * @ingroup group_driver_fw
 */

/*
 * drv_osal.h —— 驱动侧 OSAL（驱动子系统唯一的 OS 入口）
 *
 * 位置与职责（D-V5-3 / D-V5-18）：
 *   驱动代码 → drv_osal.h ─┬─ adapter/osal/<os>/   直调 RTOS 原生 API（默认，能力完整）
 *                          └─ adapter/osal/kal/    转发内核子系统的 KAL（保证可编）
 *
 * 为什么保留两条后端：
 *   原生后端给驱动完整能力（中断屏蔽、临界区嵌套、精确延时）；
 *   KAL 后端保证"某 RTOS 还没写原生适配"时仍能编过、跑得动。
 *   两者语义必须一致 —— 由 tests/drv_osal_conformance 用同一份断言各跑一遍（D-V5-19）。
 *
 * 硬约束：
 *   - 本头之后的任何驱动代码都不得 include RTOS 头（check_deps.py 的 R2 拦）
 *   - 两条后端只允许出现在 adapter/osal/ 内
 *   - 内核子系统（kernel/components）**禁止**依赖本层，方向不能倒
 */

#ifndef DRV_OSAL_H
#define DRV_OSAL_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 能力位：与 KAL 的 OSAL_CAP_* 同义，但驱动只关心自己用到的四项。
 * 为什么另起一套而不是直接复用 KAL 的宏：驱动层不该 include kal.h，
 * 否则"驱动 → KAL"就从"经 adapter 转发"变成"直接依赖"，两条后端的意义就没了。 */
#define DRV_CAP_BLOCKING   (1u << 0)
#define DRV_CAP_CRIT       (1u << 1)   /* 有真正的临界区原语（不是退化成锁） */
#define DRV_CAP_ISR        (1u << 2)   /* 能识别 ISR 上下文 */
#define DRV_CAP_PRECISE_US (1u << 3)   /* 延时精度 <= 100 us */

/* ─────────── 句柄类型（两种后端共用，必须放在条件编译之外）─────────── */

typedef struct drv_mutex *drv_mutex_t;
typedef uint32_t          drv_crit_key_t;

/* mem 至少 DRV_MUTEX_MEM_BYTES 字节，且必须对齐到指针宽度。
 *
 * V0.5 修正：原值 64 是**错的** —— FreeRTOS 后端的 struct drv_mutex 里含
 * StaticSemaphore_t（视 configUSE_TRACE_FACILITY 等约 52–80 B）+ 句柄 + 标志，
 * 实际 72–96 B。按 64 分配会越界写，且破坏的是相邻全局变量，症状极难定位。
 * 各后端在自己文件里用 _Static_assert 证明"我的结构装得下"，这里给足余量。
 */
#define DRV_MUTEX_MEM_BYTES 96u

/* 后端名（"posix" / "freertos" / "zephyr" / "kal"）：诊断与用例断言用。
 *
 * KAL 后端下函数原型不生效 —— 它们在文件末尾以内联形式给出（见那里）。
 * 两者只能有一份，否则 "static declaration follows non-static" 直接编译失败。 */
#if !defined(DRV_OSAL_BACKEND_KAL)

const char *drv_osal_backend(void);
uint32_t    drv_osal_caps(void);
int         drv_osal_init(void);

/* ─────────── 互斥量（静态分配，零 malloc）─────────── */

int drv_mutex_create_static(drv_mutex_t *out, const char *name, void *mem);
int drv_mutex_lock(drv_mutex_t m, uint64_t timeout_us);
int drv_mutex_unlock(drv_mutex_t m);
int drv_mutex_delete(drv_mutex_t m);

/* ─────────── 临界区（可嵌套，返回的 key 必须 LIFO 配对）─────────── */

drv_crit_key_t drv_crit_enter(void);
void           drv_crit_exit(drv_crit_key_t key);

/* ─────────── 上下文与延时 ─────────── */

/* 1 = 当前在中断上下文。posix 后端恒为 0（没有真实 ISR，不假装有） */
uint8_t drv_in_isr(void);

/* 允许调度的延时；< 1 ms 的精度不保证，需要精确忙等请用 hdf_udelay */
void drv_sleep_us(uint64_t us);

#endif /* !DRV_OSAL_BACKEND_KAL */

#ifdef __cplusplus
}
#endif

/* ═══════════════════════════════════════════════════════════════════════
 * 后端 = KAL 时：薄壳本身就是纯转发，直接内联
 *
 * 为什么这样做（V0.5 实测）：把 8 个包装函数编成 drv_osal_kal.c 一个 TU，
 * 会给固件稳定增加约 200 B —— 而它一行逻辑都没有，纯转发。ARM 上的体积
 * 验收线是"重构前后 ≤64 B"，这 200 B 会让"结构重排零成本"这条判据失真。
 * 内联之后：没有额外 TU、没有调用开销、行为完全一样（错误码映射仍是同一套）。
 *
 * 代价：本头在 KAL 后端下需要 include "kal.h"。整个 driver/ 里只有
 * adapter/osal/ 允许这么做（它就是 OS 适配边界），check_deps 对此有白名单。
 * ═══════════════════════════════════════════════════════════════════════ */
#if defined(DRV_OSAL_BACKEND_KAL)

#include "kal.h"

static inline const char *drv_osal_backend(void) { return "kal"; }

static inline uint32_t drv_osal_caps(void)
{
    uint32_t k = osal_caps();
    uint32_t c = 0u;
    if ((k & OSAL_CAP_BLOCKING) != 0u) c |= DRV_CAP_BLOCKING;
    if ((k & OSAL_CAP_ISR_API)  != 0u) c |= DRV_CAP_ISR;
    c |= DRV_CAP_CRIT;      /* KAL 契约保证临界区成对可嵌套 */
    return c;                /* 刻意不给 DRV_CAP_PRECISE_US：精度按平台而异 */
}

static inline int drv_osal_init(void) { return 0; }   /* KAL 由 osal_init 负责 */

static inline int drv_mutex_create_static(drv_mutex_t *out, const char *name, void *mem)
{
    if (out == NULL) return -1;
    osal_mutex_t m = NULL;
    if (osal_mutex_create_static(&m, name, mem) != OSAL_OK) return -1;
    *out = (drv_mutex_t)m;   /* 两个句柄都是不透明指针，布局一致 */
    return 0;
}

static inline int drv_mutex_lock(drv_mutex_t m, uint64_t timeout_us)
{
    int rc = osal_mutex_lock((osal_mutex_t)m, timeout_us);
    if (rc == OSAL_OK) return 0;
    return (rc == OSAL_E_TIMEOUT) ? -2 : -1;
}

static inline int drv_mutex_unlock(drv_mutex_t m)
{
    return (osal_mutex_unlock((osal_mutex_t)m) == OSAL_OK) ? 0 : -1;
}

static inline int drv_mutex_delete(drv_mutex_t m)
{
    return (osal_mutex_delete((osal_mutex_t)m) == OSAL_OK) ? 0 : -1;
}

static inline drv_crit_key_t drv_crit_enter(void) { return (drv_crit_key_t)osal_crit_enter(); }
static inline void           drv_crit_exit(drv_crit_key_t key) { osal_crit_exit((osal_crit_key_t)key); }
static inline uint8_t        drv_in_isr(void) { return osal_in_isr(); }
static inline void           drv_sleep_us(uint64_t us) { (void)osal_thread_sleep_us(us, NULL); }

#endif /* DRV_OSAL_BACKEND_KAL */

#endif /* DRV_OSAL_H */
