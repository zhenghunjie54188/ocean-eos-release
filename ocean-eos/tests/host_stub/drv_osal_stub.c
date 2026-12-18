/*
 * drv_osal_stub.c —— 逻辑自检用的驱动侧 OSAL 桩（**不是后端，禁止进固件**）
 *
 * 只为让 framework 的三张表与 manager 能在没有 RTOS 的主机上跑：
 *   - 临界区：空实现（单线程用例，没有并发需要保护）
 *   - 互斥量：退化成"永远成功"，并把最后一次入参记下来供断言（这里没有断言用到，留作扩展）
 *   - 延时：什么都不做（用例不依赖真实时延）
 *
 * 为什么不给 drv_osal_kal / posix 的语义：那是 adapter 的职责，由
 * tests/driver/test_drv_osal.c 在真机上验。这里只要"能链接、不阻塞"。
 */

#include <stddef.h>
#include <stdint.h>

#include "drv_osal.h"

static uint32_t g_depth;

const char *drv_osal_backend(void) { return "stub"; }
uint32_t    drv_osal_caps(void) { return DRV_CAP_BLOCKING | DRV_CAP_CRIT; }
int         drv_osal_init(void) { return 0; }

int drv_mutex_create_static(drv_mutex_t *out, const char *name, void *mem)
{
    (void)name;
    if (out == NULL || mem == NULL) return -1;
    *out = (drv_mutex_t)mem;
    return 0;
}

int drv_mutex_lock(drv_mutex_t m, uint64_t timeout_us)
{
    (void)timeout_us;
    return (m != NULL) ? 0 : -1;
}

int drv_mutex_unlock(drv_mutex_t m) { return (m != NULL) ? 0 : -1; }
int drv_mutex_delete(drv_mutex_t m) { (void)m; return 0; }

drv_crit_key_t drv_crit_enter(void) { return ++g_depth; }
void           drv_crit_exit(drv_crit_key_t key) { (void)key; if (g_depth > 0u) g_depth--; }

uint8_t drv_in_isr(void) { return 0u; }
void    drv_sleep_us(uint64_t us) { (void)us; }
