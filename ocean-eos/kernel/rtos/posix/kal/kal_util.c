/*
 * kal_util.c —— posix 端口的跨能力域 helper（唯一的一份）
 *
 * V0.5 拆成 5 个 TU 后，这些 helper 一度做成 static inline 塞在私有头里。
 * 那是错的：-Og 下每个 TU 会各留一份副本，改成 always_inline 又会在每个调用点
 * 各展开一次 —— 两种做法都会让"拆文件"变成"固件变大"。
 * 正解是只留一份：声明在 kal_port_priv.h，定义在这里，谁用谁调用。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

uint64_t now_us_mono(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000);
}

/* 把"相对微秒超时"转成 CLOCK_MONOTONIC 绝对时刻 */
void abs_mono(uint64_t timeout_us, struct timespec *ts)
{
    uint64_t target = now_us_mono() + timeout_us;
    ts->tv_sec  = (time_t)(target / 1000000ull);
    ts->tv_nsec = (long)((target % 1000000ull) * 1000ull);
}

/* cond 统一用 MONOTONIC 时钟，否则默认 REALTIME 会被系统改时间影响 */
int cond_init_mono(pthread_cond_t *c)
{
    pthread_condattr_t a;
    int rc;
    if ((rc = pthread_condattr_init(&a)) != 0) return OSAL_E_STATE;
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
    rc = pthread_cond_init(c, &a);
    pthread_condattr_destroy(&a);
    return (rc == 0) ? OSAL_OK : OSAL_E_STATE;
}

/* 统一把 pthread 返回值映射成 OSAL 错误码 */
int map_pthread(int rc, int on_timeout)
{
    switch (rc) {
    case 0:             return OSAL_OK;
    case ETIMEDOUT:     return on_timeout ? OSAL_E_TIMEOUT : OSAL_E_STATE;
    case EBUSY:         return OSAL_E_BUSY;
    case ENOMEM:        return OSAL_E_NOMEM;
    case EINVAL:        return OSAL_E_INVAL;
    case EPERM:         return OSAL_E_PERM;
    default:            return OSAL_E_STATE;
    }
}
