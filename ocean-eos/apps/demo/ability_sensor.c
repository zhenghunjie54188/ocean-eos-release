/*
 * ability_sensor.c —— 周期采样温湿度，超阈值发告警
 *
 * 这是 V0.0.0.0 计划里的第三个 Ability，也是整条链路最完整的一次演示：
 *   定时器 → 按角色取设备 → 调 sensor 服务 → 事件发布 → 另一个 Ability 响应
 *
 * 注意降级：板子上没有 sensor.temp_main 角色时（例如 host 目标），
 * 本 Ability 仍然创建成功，只是不采样——一块没插传感器的板子不该让整机起不来。
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "fnd_ability.h"
#include "fnd_app.h"        /* V0.6 W7：角色依赖注入（fnd_app_get） */
#include "fnd_event.h"
#include "fnd_timer.h"
#include "fnd_topics.h"

#include "demo_abilities.h"

#define SAMPLE_PERIOD_US 1000000ull      /* 1 s */
#define TEMP_ALARM_C     60.0f

static fnd_dev_t   g_sensor;
static fnd_timer_t g_timer;
static volatile uint32_t g_samples;
static volatile uint32_t g_alarms;

static void on_sample(void *arg)
{
    (void)arg;

    if (g_sensor == NULL) return;

    float t = 0.0f, h = 0.0f;
    if (fnd_sensor_read(g_sensor, &t, &h) != FND_OK) return;

    g_samples++;

    /* 采样值发出去：谁关心谁订阅，采样 Able 不关心下游是谁 */
    struct { float temp; float rh; } sample = { t, h };
    (void)fnd_event_publish(FND_TOPIC_SENSOR_SAMPLE, &sample, sizeof(sample), 0);

    if (t > TEMP_ALARM_C) {
        g_alarms++;
        (void)fnd_event_publish(FND_TOPIC_TEMP_ALARM, &t, sizeof(t), 0);
    }
}

static int sensor_create(void)
{
    g_sensor = fnd_app_get(NULL, "sensor.temp_main");   /* 无独立 ctx，全局角色解析 */

    if (g_sensor == NULL) {
        printf("[sensor] 角色 sensor.temp_main 缺失，进入降级模式（不采样）\n");
    }
    return 0;                        /* 降级而不是失败 */
}

static int sensor_start(void)
{
    if (g_sensor == NULL) return 0;

    if (fnd_timer_create(&g_timer, "sensor", on_sample, NULL,
                         SAMPLE_PERIOD_US, 1) != FND_OK)
        return -1;
    return (fnd_timer_start(g_timer, SAMPLE_PERIOD_US) == FND_OK) ? 0 : -1;
}

static void sensor_stop(void)
{
    if (g_timer != NULL) {
        (void)fnd_timer_stop(g_timer);
        (void)fnd_timer_destroy(g_timer);      /* A3：归还槽位 */
        g_timer = NULL;
    }
}

static void sensor_destroy(void)
{
    if (g_sensor != NULL) {
        (void)fnd_app_put(NULL, g_sensor);
        g_sensor = NULL;
    }
}

uint32_t demo_sensor_samples(void) { return g_samples; }
uint32_t demo_sensor_alarms(void)  { return g_alarms; }

const fnd_ability_t *demo_ability_sensor(void)
{
    static const fnd_ability_t ab = {
        .name = "ability.sensor",
        .on_create = sensor_create, .on_start = sensor_start,
        .on_stop = sensor_stop, .on_destroy = sensor_destroy,
    };
    return &ab;
}
