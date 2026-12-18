/*
 * sys_arch.c —— lwIP 的 OSAL 适配（V0.2 / W3）
 *
 * 这是整个 W3 里唯一同时认识 lwIP 与 OSAL 的文件。
 * 它证明的事：lwIP 只要求 5 类 OS 原语（信号量、互斥、邮箱、线程、时间），
 * 这些 OSAL 全都有；换内核时改的是 OSAL 的 port，不是这里。
 *
 * 静态池账（写进 RAM 账，别让它悄悄长）：
 *   sem    8 × 256 B  = 2048 B
 *   mbox   8 × 384 B  = 3072 B
 *   mutex  4 × 256 B  = 1024 B
 *   线程：不在本文件里（走 fnd_task 的统一栈池，见 fnd_task.h）
 *   ────────────────────────────────
 *   合计 ≈ 6.1 KB
 *
 * 池子满了返回 ERR_MEM 而不是等——lwIP 会把它当"资源不足"处理，
 * 比在分配点阻塞到死要好查得多。
 */

#include <stddef.h>
#include <string.h>

#include "lwip/opt.h"
#include "lwip/sys.h"
#include "lwip/err.h"
#include "lwip/stats.h"

#include "kal.h"
#include "fnd_task.h"

/* ─────────────────────────── 静态池 ─────────────────────────── */

#define SYS_SEM_MAX     8
#define SYS_MBOX_MAX    8
/* LWIP_TCPIP_CORE_LOCKING 默认是 1（lwIP 2.2），tcpip_init 会建一个全局
   lock_tcpip_core 互斥量；再留几个给 netconn。 */
#define SYS_MUTEX_MAX   4
#define SYS_OBJ_MEM     256u
#define SYS_MBOX_MEM    384u
#define SYS_STACK_MAX   4096u     /* 超过它就拒绝：栈不在预算内的线程不能建 */

/*
 * mem[] 一律放在结构体**第一个**字段。
 *
 * 原因（UBSan 抓到的）：OSAL 的静态对象是就地构造的（把 mem 强转成
 * struct osal_queue/osal_sem），而 pthread 类型要求 8 字节对齐。
 * 若 mem 前面还有 uint8_t + 指针 + uint32_t，偏移会是 20 这样的值，
 * 后面所有成员访问都落在未对齐地址上：
 *   "member access within misaligned address ... requires 8 byte alignment"
 * 在 x86 上能跑（只是慢），到 ARM 上是硬件异常，必须在这里就挡住。
 */
typedef struct {
    uint8_t  mem[SYS_OBJ_MEM];
    uint8_t  used;
    osal_sem_t h;
} sem_slot_t;

typedef struct {
    uint8_t    mem[SYS_MBOX_MEM];
    uint8_t    used;
    osal_queue_t h;
    uint32_t   depth;
} mbox_slot_t;

typedef struct {
    uint8_t  mem[SYS_OBJ_MEM];
    uint8_t  used;
    osal_mutex_t h;
} mutex_slot_t;

static sem_slot_t   g_sem[SYS_SEM_MAX];
static mbox_slot_t  g_mbox[SYS_MBOX_MAX];
static mutex_slot_t g_mutex[SYS_MUTEX_MAX];

/* 线程句柄占位：lwIP 只把它当"非 NULL 即成功"，不 deref。
   真正的线程由 fnd_task_spawn 管理（统一栈预算，见 fnd_task.h 开头）。 */
static int g_thread_marker;

static const u32_t SYS_ARCH_TIMEOUT_V = SYS_ARCH_TIMEOUT;

/*
 * ms → us。**lwIP 的约定与 POSIX 相反**：timeout == 0 表示"永久等待"，
 * 非 0 才是毫秒上限（SYS_ARCH_TIMEOUT 是返回值，不是入参）。
 *
 * 这一条搞反的后果不小：tcpip 线程在 connect 后调用
 *   sys_arch_sem_wait(LWIP_API_MSG_SEM(msg), 0)
 * 等连接建立，如果 0 被当成"不等待"，它会立刻返回，
 * 紧接着的 LWIP_ASSERT("state!", state != NETCONN_CONNECT) 必炸。
 * 现象是 "lwip assert: state!" 直接 abort，看不出跟超时语义有关。
 */
static uint64_t to_us(u32_t timeout_ms)
{
    return (timeout_ms == 0u) ? OSAL_WAIT_FOREVER : (uint64_t)timeout_ms * 1000u;
}

/* ─────────────────────────── 时间 ─────────────────────────── */

u32_t sys_now(void)
{
    return (u32_t)osal_time_ms();
}

void sys_init(void)
{
    /* 静态池已经是零初始化；这里留空是有意的占位：
       以后若加"启动时自检池子完整性"，位置在这里。 */
}

/* ─────────────────────────── 临界区 ─────────────────────────── */

sys_prot_t sys_arch_protect(void)
{
    return (sys_prot_t)osal_crit_enter();
}

void sys_arch_unprotect(sys_prot_t pval)
{
    osal_crit_exit((osal_crit_key_t)pval);
}

/* ─────────────────────────── 信号量 ─────────────────────────── */

err_t sys_sem_new(sys_sem_t *sem, u8_t count)
{
    if (sem == NULL) return ERR_ARG;
    *sem = SYS_SEM_NULL;

    for (uint32_t i = 0; i < SYS_SEM_MAX; i++) {
        if (g_sem[i].used) continue;

        osal_sem_t h = NULL;
        if (osal_sem_create_static(&h, "lwip_sem", count, 0xFFFFu, g_sem[i].mem) != OSAL_OK)
            return ERR_MEM;

        g_sem[i].used = 1;
        g_sem[i].h = h;
        *sem = (sys_sem_t)&g_sem[i];
        return ERR_OK;
    }
    return ERR_MEM;
}

static sem_slot_t *sem_of(sys_sem_t *sem)
{
    if (sem == NULL || *sem == SYS_SEM_NULL) return NULL;
    sem_slot_t *s = (sem_slot_t *)(*sem);
    return s->used ? s : NULL;
}

void sys_sem_free(sys_sem_t *sem)
{
    sem_slot_t *s = sem_of(sem);
    if (s == NULL) return;
    s->used = 0;
    s->h = NULL;
    *sem = SYS_SEM_NULL;
}

void sys_sem_signal(sys_sem_t *sem)
{
    sem_slot_t *s = sem_of(sem);
    if (s != NULL) (void)osal_sem_post(s->h);
}

void sys_sem_signal_isr(sys_sem_t *sem)
{
    sem_slot_t *s = sem_of(sem);
    if (s != NULL) (void)osal_sem_post_from_isr(s->h);
}

u32_t sys_arch_sem_wait(sys_sem_t *sem, u32_t timeout)
{
    sem_slot_t *s = sem_of(sem);
    if (s == NULL) return SYS_ARCH_TIMEOUT_V;

    uint64_t t0 = osal_time_us();
    int rc = osal_sem_wait(s->h, to_us(timeout));
    if (rc != OSAL_OK) return SYS_ARCH_TIMEOUT_V;

    return (u32_t)((osal_time_us() - t0) / 1000u);
}

int sys_sem_valid(sys_sem_t *sem)
{
    return (sem_of(sem) != NULL) ? 1 : 0;
}

void sys_sem_set_invalid(sys_sem_t *sem)
{
    if (sem != NULL) *sem = SYS_SEM_NULL;
}

/* ─────────────────────────── 互斥量 ─────────────────────────── */

err_t sys_mutex_new(sys_mutex_t *mutex)
{
    if (mutex == NULL) return ERR_ARG;
    *mutex = SYS_MUTEX_NULL;

    for (uint32_t i = 0; i < SYS_MUTEX_MAX; i++) {
        if (g_mutex[i].used) continue;

        osal_mutex_t h = NULL;
        if (osal_mutex_create_static(&h, "lwip_mtx", g_mutex[i].mem) != OSAL_OK)
            return ERR_MEM;

        g_mutex[i].used = 1;
        g_mutex[i].h = h;
        *mutex = (sys_mutex_t)&g_mutex[i];
        return ERR_OK;
    }
    return ERR_MEM;
}

static mutex_slot_t *mutex_of(sys_mutex_t *mutex)
{
    if (mutex == NULL || *mutex == SYS_MUTEX_NULL) return NULL;
    mutex_slot_t *m = (mutex_slot_t *)(*mutex);
    return m->used ? m : NULL;
}

void sys_mutex_free(sys_mutex_t *mutex)
{
    mutex_slot_t *m = mutex_of(mutex);
    if (m == NULL) return;
    m->used = 0;
    m->h = NULL;
    *mutex = SYS_MUTEX_NULL;
}

void sys_mutex_lock(sys_mutex_t *mutex)
{
    mutex_slot_t *m = mutex_of(mutex);
    if (m != NULL) (void)osal_mutex_lock(m->h, OSAL_WAIT_FOREVER);
}

void sys_mutex_unlock(sys_mutex_t *mutex)
{
    mutex_slot_t *m = mutex_of(mutex);
    if (m != NULL) (void)osal_mutex_unlock(m->h);
}

int sys_mutex_valid(sys_mutex_t *mutex)
{
    return (mutex_of(mutex) != NULL) ? 1 : 0;
}

void sys_mutex_set_invalid(sys_mutex_t *mutex)
{
    if (mutex != NULL) *mutex = SYS_MUTEX_NULL;
}

/* ─────────────────────────── 邮箱（消息队列）─────────────────────────── */

err_t sys_mbox_new(sys_mbox_t *mbox, int size)
{
    if (mbox == NULL || size <= 0) return ERR_ARG;
    *mbox = SYS_MBOX_NULL;

    if ((uint32_t)size > 16u) return ERR_MEM;    /* 超过池预算就拒绝，别静默吃满 */

    for (uint32_t i = 0; i < SYS_MBOX_MAX; i++) {
        if (g_mbox[i].used) continue;

        osal_queue_t h = NULL;
        if (osal_queue_create_static(&h, "lwip_mbox", sizeof(void *), (uint32_t)size,
                                     g_mbox[i].mem) != OSAL_OK)
            return ERR_MEM;

        g_mbox[i].used = 1;
        g_mbox[i].h = h;
        g_mbox[i].depth = (uint32_t)size;
        *mbox = (sys_mbox_t)&g_mbox[i];
        return ERR_OK;
    }
    return ERR_MEM;
}

static mbox_slot_t *mbox_of(sys_mbox_t *mbox)
{
    if (mbox == NULL || *mbox == SYS_MBOX_NULL) return NULL;
    mbox_slot_t *m = (mbox_slot_t *)(*mbox);
    return m->used ? m : NULL;
}

void sys_mbox_free(sys_mbox_t *mbox)
{
    mbox_slot_t *m = mbox_of(mbox);
    if (m == NULL) return;
    m->used = 0;
    m->h = NULL;
    m->depth = 0;
    *mbox = SYS_MBOX_NULL;
}

void sys_mbox_post(sys_mbox_t *mbox, void *msg)
{
    mbox_slot_t *m = mbox_of(mbox);
    if (m == NULL) return;
    (void)osal_queue_put(m->h, &msg, OSAL_WAIT_FOREVER);
}

err_t sys_mbox_trypost(sys_mbox_t *mbox, void *msg)
{
    mbox_slot_t *m = mbox_of(mbox);
    if (m == NULL) return ERR_ARG;
    return (osal_queue_put(m->h, &msg, 0) == OSAL_OK) ? ERR_OK : ERR_MEM;
}

err_t sys_mbox_trypost_fromisr(sys_mbox_t *mbox, void *msg)
{
    mbox_slot_t *m = mbox_of(mbox);
    if (m == NULL) return ERR_ARG;
    return (osal_queue_put_from_isr(m->h, &msg) == OSAL_OK) ? ERR_OK : ERR_MEM;
}

u32_t sys_arch_mbox_fetch(sys_mbox_t *mbox, void **msg, u32_t timeout)
{
    mbox_slot_t *m = mbox_of(mbox);
    if (m == NULL) return SYS_ARCH_TIMEOUT_V;

    void *out = NULL;
    uint64_t t0 = osal_time_us();
    int rc = osal_queue_get(m->h, &out, to_us(timeout));
    if (rc != OSAL_OK) return SYS_ARCH_TIMEOUT_V;

    if (msg != NULL) *msg = out;
    return (u32_t)((osal_time_us() - t0) / 1000u);
}

u32_t sys_arch_mbox_tryfetch(sys_mbox_t *mbox, void **msg)
{
    mbox_slot_t *m = mbox_of(mbox);
    if (m == NULL) return SYS_ARCH_TIMEOUT_V;

    void *out = NULL;
    if (osal_queue_get(m->h, &out, 0) != OSAL_OK) return SYS_ARCH_TIMEOUT_V;
    if (msg != NULL) *msg = out;
    return 0u;
}

int sys_mbox_valid(sys_mbox_t *mbox)
{
    return (mbox_of(mbox) != NULL) ? 1 : 0;
}

void sys_mbox_set_invalid(sys_mbox_t *mbox)
{
    if (mbox != NULL) *mbox = SYS_MBOX_NULL;
}

/* ─────────────────────────── 线程 ─────────────────────────── */

sys_thread_t sys_thread_new(const char *name, lwip_thread_fn thread, void *arg,
                            int stacksize, int prio)
{
    if (thread == NULL) return NULL;

    uint32_t want = (stacksize > 0) ? (uint32_t)stacksize : SYS_STACK_MAX;
    if (want > SYS_STACK_MAX) return NULL;       /* 超预算的栈不允许 */

    /*
     * 走 fnd_task_spawn 而不是 osal_thread_create：
     * 组件的栈必须进统一预算（FND_TASK_POOL_BUDGET），否则 20 个组件各起一个
     * 线程时 RAM 会悄悄爆掉，而爆掉的地方通常不是加线程的那次提交。
     * 代价：拿不到线程句柄，也没法单独删——协议栈线程本来就该活到关机。
     */
    fnd_task_cfg_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.name        = (name != NULL) ? name : "lwip";
    cfg.fn          = thread;
    cfg.arg         = arg;
    cfg.stack_bytes = want;
    cfg.prio        = (prio <= 0) ? 1u : (uint8_t)prio;
    cfg.owner       = "net";

    if (fnd_task_spawn(&cfg) != FND_OK) return NULL;

    g_thread_marker = 1;
    return (sys_thread_t)&g_thread_marker;
}
