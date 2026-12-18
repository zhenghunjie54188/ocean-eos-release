/*
 * timer.c —— 定时器封装
 *
 * 只是把 osal_timer 的静态内存与错误码翻译一下，不增加任何语义。
 * 加这一层是为了守住 R3：应用层不许 include osal/。
 */

#include <stddef.h>

#include "fnd_timer.h"
#include "kal.h"

#define FND_TIMER_MAX 4

/* osal_timer 的对象大小由 port 决定，这里给足静态空间（native 约 100 字节） */
static uint8_t g_timer_mem[FND_TIMER_MAX][256] __attribute__((aligned(16)));
static uint8_t g_used[FND_TIMER_MAX];

int fnd_timer_create(fnd_timer_t *out, const char *name, fnd_timer_fn fn,
                     void *arg, uint64_t period_us, uint8_t auto_reload)
{
    if (out == NULL || fn == NULL || period_us == 0) return FND_E_INVAL;

    for (int i = 0; i < FND_TIMER_MAX; i++) {
        if (g_used[i]) continue;

        osal_timer_t t;
        int rc = osal_timer_create_static(&t, name, (osal_timer_fn_t)fn, arg,
                                          period_us, auto_reload, g_timer_mem[i]);
        if (rc != OSAL_OK) return FND_E_STATE;

        g_used[i] = 1;
        *out = (fnd_timer_t)t;
        return FND_OK;
    }
    return FND_E_FULL;
}

int fnd_timer_start(fnd_timer_t t, uint64_t first_delay_us)
{
    if (t == NULL) return FND_E_INVAL;
    int rc = osal_timer_start((osal_timer_t)t, first_delay_us);
    return (rc == OSAL_OK) ? FND_OK : FND_E_STATE;
}

int fnd_timer_stop(fnd_timer_t t)
{
    if (t == NULL) return FND_E_INVAL;
    int rc = osal_timer_stop((osal_timer_t)t);
    return (rc == OSAL_OK) ? FND_OK : FND_E_STATE;
}

int fnd_timer_destroy(fnd_timer_t t)
{
    if (t == NULL) return FND_E_INVAL;

    /* 通过槽位地址反查索引：g_timer_mem[i] 就是 osal_timer 对象的地址 */
    for (int i = 0; i < FND_TIMER_MAX; i++) {
        if ((fnd_timer_t)g_timer_mem[i] == t) {
            (void)osal_timer_delete((osal_timer_t)t);
            g_used[i] = 0;
            return FND_OK;
        }
    }
    return FND_E_INVAL;
}
