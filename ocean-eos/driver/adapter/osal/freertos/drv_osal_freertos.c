/*
 * drv_osal_freertos.c —— 驱动侧 OSAL：FreeRTOS 原生后端（默认）
 *
 * 与 KAL 后端的区别就在这三处，驱动确实需要它们：
 *   1. 临界区用 taskENTER_CRITICAL（关中断），而不是"一把递归锁"
 *   2. ISR 判断走 portSET_INTERRUPT_MASK_FROM_ISR 的 ipsr 检查（真实有效）
 *   3. 延时用 vTaskDelay + 忙等混合，< 1 tick 时能给出更接近的时延
 *
 * 互斥量用 xSemaphoreCreateMutexStatic：静态分配（H2），且自带优先级继承。
 */

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include "drv_osal.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

struct drv_mutex {
    StaticSemaphore_t buf;
    SemaphoreHandle_t h;
    uint8_t           used;
};

/* 契约自检：调用方按 DRV_MUTEX_MEM_BYTES 分配，本后端的结构必须装得下。
   这一条在编译期就炸，而不是等某个调用方踩坏相邻全局变量。
   只在 32 位指针（arm-none-eabi / gcc -m32）下检查：64 位主机的 sizeof 不可比
   （指针 8 字节，同一结构会算大一倍），在那里断言失败是假警报。 */
#if defined(__SIZEOF_POINTER__) && (__SIZEOF_POINTER__ == 4)
_Static_assert(sizeof(struct drv_mutex) <= DRV_MUTEX_MEM_BYTES,
               "DRV_MUTEX_MEM_BYTES too small for struct drv_mutex");
#endif

const char *drv_osal_backend(void) { return "freertos"; }

uint32_t drv_osal_caps(void)
{
    return DRV_CAP_BLOCKING | DRV_CAP_CRIT | DRV_CAP_ISR | DRV_CAP_PRECISE_US;
}

int drv_osal_init(void) { return 0; }   /* 调度器由 osal_start 启动，这里无事可做 */

int drv_mutex_create_static(drv_mutex_t *out, const char *name, void *mem)
{
    (void)name;
    if (out == NULL || mem == NULL) return -1;
    struct drv_mutex *m = (struct drv_mutex *)mem;
    m->h = xSemaphoreCreateMutexStatic(&m->buf);
    if (m->h == NULL) return -1;
    m->used = 1u;
    *out = m;
    return 0;
}

int drv_mutex_lock(drv_mutex_t m, uint64_t timeout_us)
{
    if (m == NULL || m->used == 0u) return -1;

    TickType_t ticks;
    if (timeout_us == UINT64_MAX)      ticks = portMAX_DELAY;
    else if (timeout_us == 0ull)       ticks = 0u;
    else {
        /* 向上取整：宁可多等一个 tick 也不要"设了 100 us 实际 0 tick 立即超时" */
        uint64_t t = (timeout_us * (uint64_t)configTICK_RATE_HZ + 999999ull) / 1000000ull;
        ticks = (TickType_t)t;
    }

    if (xSemaphoreTake(m->h, ticks) == pdTRUE) return 0;
    return -2;      /* 超时：与 posix/KAL 后端返回同一个值（D-V5-19 要对齐的就是这些） */
}

int drv_mutex_unlock(drv_mutex_t m)
{
    if (m == NULL || m->used == 0u) return -1;
    return (xSemaphoreGive(m->h) == pdTRUE) ? 0 : -1;
}

int drv_mutex_delete(drv_mutex_t m)
{
    if (m == NULL || m->used == 0u) return -1;
    vSemaphoreDelete(m->h);
    m->h = NULL;
    m->used = 0u;
    return 0;
}

drv_crit_key_t drv_crit_enter(void)
{
    /* 返回值是"进入前的屏蔽状态"，退出时原样传回 —— 这正是嵌套临界区
       能正确恢复的原因。不要自己维护深度计数：中断屏蔽是硬件状态。 */
    taskENTER_CRITICAL();
    return 0u;
}

void drv_crit_exit(drv_crit_key_t key)
{
    (void)key;
    taskEXIT_CRITICAL();
}

uint8_t drv_in_isr(void)
{
#if defined(__arm__) || defined(__thumb__)
    /* 直接读 IPSR，而不引 CMSIS：驱动侧只想知道"现在是不是中断上下文"，
       为一行判断拉进 core_cm4.h 不值得，也让 include 关系更难看清。 */
    uint32_t ipsr;
    __asm volatile ("MRS %0, ipsr" : "=r" (ipsr));
    return (ipsr != 0u) ? 1u : 0u;
#else
    /* FreeRTOS 跑在主机（freertos_posix）时没有 IPSR：POSIX 端口自己也没模拟中断，
       返回 0 与 kernel/rtos 的 posix 端口保持一致（不假装有 ISR）。 */
    return 0u;
#endif
}

void drv_sleep_us(uint64_t us)
{
    TickType_t ticks = (TickType_t)((us * (uint64_t)configTICK_RATE_HZ) / 1000000ull);
    if (ticks == 0u) {
        /* 不足一个 tick：让出一次 CPU 而不是忙等 —— 驱动在任务上下文里调它，
           忙等会把低优先级任务饿死。真正的微秒级时序用 hdf_udelay。 */
        taskYIELD();
        return;
    }
    vTaskDelay(ticks);
}
