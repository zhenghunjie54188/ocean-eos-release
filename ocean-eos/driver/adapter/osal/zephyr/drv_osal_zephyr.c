/*
 * drv_osal_zephyr.c —— 驱动侧 OSAL：Zephyr 原生后端
 *
 * 状态：与 kernel/rtos/zephyr 同步为"接口对齐，未实测"（bundle.json status: stub）。
 * 为什么不直接转发 KAL：驱动要用的是 k_mutex 的优先级继承与 k_is_in_isr 的
 * 真实上下文判断，KAL 在 Zephyr 上也是薄封装，绕一层只会多一次调用。
 */

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include "drv_osal.h"

#include <zephyr/kernel.h>

struct drv_mutex {
    struct k_mutex m;
    uint8_t        used;
};


/* 契约自检：调用方按 DRV_MUTEX_MEM_BYTES 分配，本后端的结构必须装得下。
   这一条在编译期就炸，而不是等某个调用方踩坏相邻全局变量。
   只在 32 位指针（arm-none-eabi / gcc -m32）下检查：64 位主机的 sizeof 不可比
   （指针 8 字节，同一结构会算大一倍），在那里断言失败是假警报。 */
#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct drv_mutex) <= DRV_MUTEX_MEM_BYTES,
               "DRV_MUTEX_MEM_BYTES too small for struct drv_mutex");
#endif

const char *drv_osal_backend(void) { return "zephyr"; }

uint32_t drv_osal_caps(void)
{
    return DRV_CAP_BLOCKING | DRV_CAP_CRIT | DRV_CAP_ISR | DRV_CAP_PRECISE_US;
}

int drv_osal_init(void) { return 0; }

int drv_mutex_create_static(drv_mutex_t *out, const char *name, void *mem)
{
    (void)name;
    if (out == NULL || mem == NULL) return -1;
    struct drv_mutex *m = (struct drv_mutex *)mem;
    (void)k_mutex_init(&m->m);
    m->used = 1u;
    *out = m;
    return 0;
}

int drv_mutex_lock(drv_mutex_t m, uint64_t timeout_us)
{
    if (m == NULL || m->used == 0u) return -1;

    k_timeout_t t;
    if (timeout_us == UINT64_MAX) t = K_FOREVER;
    else if (timeout_us == 0ull)  t = K_NO_WAIT;
    else                          t = K_USEC((int64_t)timeout_us);

    return (k_mutex_lock(&m->m, t) == 0) ? 0 : -2;
}

int drv_mutex_unlock(drv_mutex_t m)
{
    if (m == NULL || m->used == 0u) return -1;
    return (k_mutex_unlock(&m->m) == 0) ? 0 : -1;
}

int drv_mutex_delete(drv_mutex_t m)
{
    if (m == NULL || m->used == 0u) return -1;
    m->used = 0u;      /* Zephyr 的静态互斥量没有 destroy：置位即视为失效 */
    return 0;
}

drv_crit_key_t drv_crit_enter(void)
{
    /* irq_lock 返回 key，且可嵌套（内部记当前中断状态），退出原样传回 */
    return (drv_crit_key_t)irq_lock();
}

void drv_crit_exit(drv_crit_key_t key) { irq_unlock((unsigned int)key); }

uint8_t drv_in_isr(void) { return k_is_in_isr() ? 1u : 0u; }

void drv_sleep_us(uint64_t us) { k_usleep((int32_t)us); }
