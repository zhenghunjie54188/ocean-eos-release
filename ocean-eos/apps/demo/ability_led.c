/*
 * ability_led.c —— 订阅心跳，翻转 LED
 *
 * 看点（这是整条分层链的终点）：
 *   1. 拿设备只认角色 "led.status"，不知道它挂在哪个 GPIO、哪个 OS
 *   2. 操作只调 fnd_led_toggle()，不出现 hdf_device_t、不出现寄存器
 *   3. 角色缺失时降级：Ability 仍能创建，只是不点灯（09 §3.1 的 DEGRADED）
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "fnd_ability.h"
#include "fnd_app.h"        /* V0.6 W7：角色依赖注入（fnd_app_get），不再直连 devmgr/devio */
#include "fnd_event.h"
#include "fnd_topics.h"

#include "demo_abilities.h"

static fnd_dev_t        g_led;
static volatile uint32_t g_toggles;

uint32_t demo_led_toggles(void) { return g_toggles; }

static void on_heartbeat(fnd_topic_t topic, const void *data, size_t len, void *arg)
{
    (void)topic; (void)data; (void)len; (void)arg;

    if (g_led == NULL) return;          /* 板子没有这个角色：静默降级 */
    if (fnd_led_toggle(g_led) == FND_OK) g_toggles++;
}

static int led_create(void)
{
    g_led = fnd_app_get(NULL, "led.status");   /* ability 无独立 ctx，用全局角色解析 */

    if (g_led == NULL) {
        /* 降级而不是失败：一块没有 LED 的板子不该让整机起不来 */
        printf("[led] 角色 led.status 缺失，进入降级模式（不点灯）\n");
        return 0;
    }

    /* 订阅放在 create：A2 之后才允许发布，订阅本身无副作用 */
    if (fnd_event_subscribe(FND_TOPIC_SYS_HEARTBEAT, on_heartbeat, NULL) != FND_OK) {
        (void)fnd_app_put(NULL, g_led);
        g_led = NULL;
        return -1;
    }
    return 0;
}

static int led_start(void)
{
    if (g_led == NULL) return 0;
    (void)fnd_led_off(g_led);           /* 起始状态明确 */
    return 0;
}

static void led_stop(void)
{
    (void)fnd_event_unsubscribe(FND_TOPIC_SYS_HEARTBEAT, on_heartbeat, NULL);
    if (g_led != NULL) (void)fnd_led_off(g_led);
}

static void led_destroy(void)
{
    if (g_led != NULL) {
        (void)fnd_app_put(NULL, g_led);   /* 归还引用 */
        g_led = NULL;
    }
}

const fnd_ability_t *demo_ability_led(void)
{
    static const fnd_ability_t ab = {
        .name = "ability.led",
        .on_create = led_create, .on_start = led_start,
        .on_stop = led_stop, .on_destroy = led_destroy,
    };
    return &ab;
}
