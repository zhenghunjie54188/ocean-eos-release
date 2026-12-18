/*
 * drv_osal_posix.c —— 驱动侧 OSAL：posix 原生后端
 *
 * 对应 OS_TARGET=native。它和 kernel/rtos/posix 是两件事：
 *   rtos/posix 给内核侧提供 KAL；本文件给**驱动侧**提供 OS 能力（默认后端）。
 * 两者都基于 pthread，但语义要求不同：驱动要临界区可嵌套、要能判 ISR，
 * 所以不能直接转发 KAL 了事（那正是 kal 后端存在的意义）。
 */

#include "drv_osal.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <time.h>

/* 临界区：驱动侧要求"可嵌套 + 不跨越阻塞调用"。用一把递归锁 + 深度计数实现：
 * 单线程重入不阻塞，跨线程互斥，语义与 FreeRTOS 的 taskENTER_CRITICAL 足够接近。 */
static pthread_mutex_t g_crit;
static pthread_once_t  g_crit_once = PTHREAD_ONCE_INIT;
static uint32_t        g_crit_depth;

static void crit_init(void)
{
    pthread_mutexattr_t a;
    (void)pthread_mutexattr_init(&a);
    (void)pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    (void)pthread_mutex_init(&g_crit, &a);
    (void)pthread_mutexattr_destroy(&a);
}

const char *drv_osal_backend(void) { return "posix"; }

uint32_t drv_osal_caps(void)
{
    return DRV_CAP_BLOCKING | DRV_CAP_CRIT | DRV_CAP_PRECISE_US;
    /* 没有 DRV_CAP_ISR：posix 主机没有中断上下文，声明了就是撒谎 */
}

int drv_osal_init(void)
{
    (void)pthread_once(&g_crit_once, crit_init);
    return 0;
}

struct drv_mutex {
    pthread_mutex_t m;
    uint8_t         used;
};


/* 契约自检：调用方按 DRV_MUTEX_MEM_BYTES 分配，本后端的结构必须装得下。
   这一条在编译期就炸，而不是等某个调用方踩坏相邻全局变量。
   只在 32 位指针（arm-none-eabi / gcc -m32）下检查：64 位主机的 sizeof 不可比
   （指针 8 字节，同一结构会算大一倍），在那里断言失败是假警报。 */
#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct drv_mutex) <= DRV_MUTEX_MEM_BYTES,
               "DRV_MUTEX_MEM_BYTES too small for struct drv_mutex");
#endif

int drv_mutex_create_static(drv_mutex_t *out, const char *name, void *mem)
{
    (void)name;
    if (out == NULL || mem == NULL) return -1;
    struct drv_mutex *m = (struct drv_mutex *)mem;
    (void)memset(m, 0, sizeof(*m));
    if (pthread_mutex_init(&m->m, NULL) != 0) return -1;
    m->used = 1u;
    *out = m;
    return 0;
}

static void to_abs(struct timespec *ts, uint64_t us)
{
    (void)clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec  += (time_t)(us / 1000000ull);
    ts->tv_nsec += (long)((us % 1000000ull) * 1000ull);
    if (ts->tv_nsec >= 1000000000L) { ts->tv_nsec -= 1000000000L; ts->tv_sec += 1; }
}

int drv_mutex_lock(drv_mutex_t m, uint64_t timeout_us)
{
    if (m == NULL || m->used == 0u) return -1;

    if (timeout_us == UINT64_MAX) return (pthread_mutex_lock(&m->m) == 0) ? 0 : -1;
    if (timeout_us == 0ull)       return (pthread_mutex_trylock(&m->m) == 0) ? 0 : -2;

    struct timespec ts;
    to_abs(&ts, timeout_us);
    int rc = pthread_mutex_timedlock(&m->m, &ts);
    return (rc == 0) ? 0 : -2;
}

int drv_mutex_unlock(drv_mutex_t m)
{
    if (m == NULL || m->used == 0u) return -1;
    return (pthread_mutex_unlock(&m->m) == 0) ? 0 : -1;
}

int drv_mutex_delete(drv_mutex_t m)
{
    if (m == NULL || m->used == 0u) return -1;
    (void)pthread_mutex_destroy(&m->m);
    m->used = 0u;
    return 0;
}

drv_crit_key_t drv_crit_enter(void)
{
    (void)pthread_once(&g_crit_once, crit_init);
    (void)pthread_mutex_lock(&g_crit);
    return ++g_crit_depth;      /* 返回深度：LIFO 校验用得上（见 conformance 用例） */
}

void drv_crit_exit(drv_crit_key_t key)
{
    (void)key;
    if (g_crit_depth > 0u) g_crit_depth--;
    (void)pthread_mutex_unlock(&g_crit);
}

uint8_t drv_in_isr(void) { return 0u; }

void drv_sleep_us(uint64_t us)
{
    struct timespec ts;
    ts.tv_sec  = (time_t)(us / 1000000ull);
    ts.tv_nsec = (long)((us % 1000000ull) * 1000ull);
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) { }
}
