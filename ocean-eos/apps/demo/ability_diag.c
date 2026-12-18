/*
 * ability_diag.c —— 心跳计数与周期性输出
 *
 * 看点：
 *   - 计数用原子自增的语义（这里单线程事件上下文，普通自增足够；注释说明理由）
 *   - on_stop 必须退订，否则 1000 次启停后订阅表满（F7 用例测的就是这条）
 */

#include <stddef.h>
#include <stdint.h>

#include "fnd_ability.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#include "log.h"

#include "demo_abilities.h"

static volatile uint32_t g_beats;

static void on_beat(fnd_topic_t topic, const void *data, size_t len, void *arg)
{
    (void)topic; (void)data; (void)len; (void)arg;
    g_beats++;
    if ((g_beats % 5u) == 0u)
        LOG_INFO("diag", "heartbeats=%u", (unsigned)g_beats);
}

static int diag_create(void)
{
    g_beats = 0;
    if (fnd_event_subscribe(FND_TOPIC_SYS_HEARTBEAT, on_beat, NULL) != FND_OK) {
        /* 订阅失败是硬错：能力起来了但收不到事件，等于空转 */
        LOG_ERROR("diag", "订阅 heartbeat 失败");
        return -1;
    }
    return 0;
}

static int diag_start(void) { return 0; }

static void diag_stop(void)
{
    (void)fnd_event_unsubscribe(FND_TOPIC_SYS_HEARTBEAT, on_beat, NULL);
}

static void diag_destroy(void) { }

uint32_t demo_diag_heartbeats(void) { return g_beats; }

const fnd_ability_t *demo_ability_diag(void)
{
    static const fnd_ability_t ab = {
        .name = "ability.diag",
        .on_create = diag_create, .on_start = diag_start,
        .on_stop = diag_stop, .on_destroy = diag_destroy,
    };
    return &ab;
}
