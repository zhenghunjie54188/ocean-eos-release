/*
 * ability_heartbeat.c —— 周期产生心跳事件
 *
 * 看点：
 *   - 周期执行用 fnd_timer（不是 osal_timer），应用层不碰 osal
 *   - 定时器回调里**只投递事件**，不做任何阻塞操作（C6）
 *   - on_stop 里销毁定时器，保证 1000 次启停不会耗尽槽位（A3）
 */

#include <stddef.h>
#include <stdint.h>

#include "fnd_ability.h"
#include "fnd_event.h"
#include "fnd_timer.h"
#include "fnd_topics.h"

#include "demo_abilities.h"

#define HEARTBEAT_PERIOD_US 100000ull   /* 100 ms */

static fnd_timer_t     g_timer;
static volatile uint32_t g_tick;

static void on_tick(void *arg)
{
    (void)arg;
    g_tick++;
    uint32_t tick = g_tick;            /* 拷一份再传：volatile 不能直接当 const void* */
    /* 定时器上下文：只入队，不阻塞、不打印 */
    (void)fnd_event_publish(FND_TOPIC_SYS_HEARTBEAT, &tick, sizeof(tick), 0);
}

static int hb_create(void)
{
    return 0;                            /* A1：不做任何耗时动作 */
}

static int hb_start(void)
{
    if (fnd_timer_create(&g_timer, "hb", on_tick, NULL,
                         HEARTBEAT_PERIOD_US, 1) != FND_OK)
        return -1;
    return (fnd_timer_start(g_timer, 0) == FND_OK) ? 0 : -1;
}

static void hb_stop(void)
{
    if (g_timer != NULL) {
        (void)fnd_timer_stop(g_timer);
        (void)fnd_timer_destroy(g_timer);   /* A3：必须归还槽位 */
        g_timer = NULL;
    }
}

static void hb_destroy(void) { }

const fnd_ability_t *demo_ability_heartbeat(void)
{
    static const fnd_ability_t ab = {
        .name = "ability.heartbeat",
        .on_create = hb_create, .on_start = hb_start,
        .on_stop = hb_stop, .on_destroy = hb_destroy,
    };
    return &ab;
}
