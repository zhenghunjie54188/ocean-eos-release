/*
 * kal_util.c —— zephyr 端口的跨能力域 helper（唯一的一份）
 *
 * V0.5 拆成 5 个 TU 后，这些 helper 一度做成 static inline 塞在私有头里。
 * 那是错的：-Og 下每个 TU 会各留一份副本，改成 always_inline 又会在每个调用点
 * 各展开一次 —— 两种做法都会让"拆文件"变成"固件变大"。
 * 正解是只留一份：声明在 kal_port_priv.h，定义在这里，谁用谁调用。
 */

#include <stddef.h>          /* NULL：不靠私有头传递包含（check_deps §5） */

#include "kal_port_priv.h"

void name_copy(char *dst, const char *src)
{
    if (src == NULL) { dst[0] = '\0'; return; }
    strncpy(dst, src, NAME_LEN - 1);
    dst[NAME_LEN - 1] = '\0';
}

/*
 * 微秒 → k_timeout_t。
 *
 * 三个坑：
 *   - 0 必须映射成 K_NO_WAIT（"不等待"），不能变成 1 tick —— 否则
 *     T3 的 timeout=0 用例会睡 10 ms。
 *   - 非零超时向上取整到 tick：向下取整会让 1 us 的超时变成"不等待"。
 *   - 乘 CONFIG_SYS_CLOCK_TICKS_PER_SEC 可能溢出 64 位以外的宽度，
 *     这里全程用 uint64，最后再钳到 int32 的 tick 上限。
 */
k_timeout_t us_to_timeout(uint64_t us)
{
    if (us == OSAL_WAIT_FOREVER) return K_FOREVER;
    if (us == 0)                 return K_NO_WAIT;

    uint64_t ticks = (us * (uint64_t)CONFIG_SYS_CLOCK_TICKS_PER_SEC + 999999ull)
                     / 1000000ull;
    if (ticks == 0) ticks = 1;
    if (ticks > (uint64_t)INT32_MAX) ticks = (uint64_t)INT32_MAX;
    return K_TICKS((int32_t)ticks);
}

/* OSAL 优先级 → Zephyr 可抢占优先级（方向相反） */
int to_z_prio(uint8_t prio)
{
    int z = (int)(OSAL_PRIO_MAX - 1u) - (int)prio;
    if (z < 0) z = 0;
    if (z > CONFIG_NUM_PREEMPT_PRIORITIES - 1) z = CONFIG_NUM_PREEMPT_PRIORITIES - 1;
    return z;
}
