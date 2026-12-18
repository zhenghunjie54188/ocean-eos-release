/*
 * sensor.c —— 传感器子系统实现（hardware 集）
 *
 * 预算：≤ 2 KB FLASH / 0.5 KB RAM（SENSOR_MAX=8 × ~56 B）。
 * 采样用 timer 回调（runtime 集），不独占线程；runtime 被裁时退化为手动
 * sensor_refresh（仍可用，无周期采样/事件发布）。
 */

#include <string.h>
#include <stdio.h>

#include "eos_subsys.h"

#include "sensor.h"
#include "fnd_err.h"
#include "fnd_devmgr.h"
#include "fnd_devio.h"
#if EOS_SUB_RUNTIME
#include "fnd_timer.h"
#include "fnd_event.h"
#include "fnd_topics.h"
#endif
#include "samgr.h"
#include "kal.h"

typedef struct {
    char        name[SENSOR_NAME_MAX];
    const char *role;
    fnd_dev_t   dev;
    float       value;
    float       delta;
    float       lo;
    float       hi;
#if EOS_SUB_RUNTIME
    fnd_timer_t timer;
#endif
    sensor_cb_t cb;
    void       *arg;
    uint32_t    period_ms;
    uint32_t    last_ms;
    uint8_t     state;         /* 0 normal / 1 high / 2 low */
    uint8_t     has_sample;
    uint8_t     used;
} sensor_slot_t;

static sensor_slot_t g_sensors[SENSOR_MAX];

static sensor_slot_t *find_slot(const char *name)
{
    if (name == NULL) return NULL;
    for (uint32_t i = 0; i < SENSOR_MAX; i++) {
        if (g_sensors[i].used && strcmp(g_sensors[i].name, name) == 0)
            return &g_sensors[i];
    }
    return NULL;
}

static void notify(sensor_slot_t *s, float v, uint8_t reason)
{
    sensor_cb_t cb = s->cb;
    void *arg = s->arg;
    if (cb != NULL) cb(s->name, v, reason, arg);

#if EOS_SUB_RUNTIME
    sensor_event_t e;
    memset(&e, 0, sizeof(e));
    memcpy(e.name, s->name, sizeof(e.name));
    e.value  = v;
    e.reason = reason;
    (void)fnd_event_publish(FND_TOPIC_SENSOR_SAMPLE, &e, sizeof(e), 0u);
#endif
}

static int sample_once(sensor_slot_t *s)
{
    if (s == NULL || s->dev == NULL) return FND_E_NODEV;

    float v = 0.0f;
    if (fnd_sensor_read(s->dev, &v, NULL) != FND_OK) return FND_E_STATE;

    uint32_t now = (uint32_t)osal_time_ms();
    uint8_t reason = 0;

    if (s->has_sample) {
        float d = v - s->value;
        if (d < 0.0f) d = -d;
        if (s->delta > 0.0f && d >= s->delta) reason |= SENSOR_EVT_DELTA;
    }

    if (s->lo < s->hi) {
        if (v >= s->hi) {
            if (s->state != 1) reason |= SENSOR_EVT_HIGH;
            s->state = 1;
        } else if (v <= s->lo) {
            if (s->state != 2) reason |= SENSOR_EVT_LOW;
            s->state = 2;
        } else {
            s->state = 0;
        }
    }

    s->value      = v;
    s->last_ms    = now;
    s->has_sample = 1;

    if (reason != 0) notify(s, v, reason);
    return FND_OK;
}

#if EOS_SUB_RUNTIME
static void sensor_timer_cb(void *arg)
{
    (void)sample_once((sensor_slot_t *)arg);
}
#endif

int sensor_register(const char *name, const char *role, uint32_t period_ms,
                    float delta, float lo, float hi)
{
    if (name == NULL || role == NULL || name[0] == '\0') return FND_E_INVAL;
    if (strlen(name) >= SENSOR_NAME_MAX) return FND_E_INVAL;
    if (find_slot(name) != NULL) return FND_E_STATE;

    sensor_slot_t *s = NULL;
    for (uint32_t i = 0; i < SENSOR_MAX; i++) {
        if (!g_sensors[i].used) { s = &g_sensors[i]; break; }
    }
    if (s == NULL) return FND_E_NOMEM;

    fnd_dev_t dev = fnd_devmgr_get_role(role);
    if (dev == NULL) return FND_E_NODEV;       /* 设备缺失：明确失败，不拖垮启动 */

    memset(s, 0, sizeof(*s));
    memcpy(s->name, name, strlen(name) + 1u);
    s->role      = role;
    s->dev       = dev;
    s->delta     = delta;
    s->lo        = lo;
    s->hi        = hi;
    s->period_ms = period_ms;
    s->used      = 1;

#if EOS_SUB_RUNTIME
    if (period_ms > 0u) {
        if (fnd_timer_create(&s->timer, s->name, sensor_timer_cb, s,
                             (uint64_t)period_ms * 1000ull, 1u) != FND_OK) {
            (void)fnd_devmgr_put(dev);
            s->used = 0;
            return FND_E_NOMEM;
        }
        if (fnd_timer_start(s->timer, (uint64_t)period_ms * 1000ull) != FND_OK) {
            (void)fnd_timer_destroy(s->timer);
            (void)fnd_devmgr_put(dev);
            s->used = 0;
            return FND_E_STATE;
        }
    }
#else
    (void)period_ms;
#endif
    return FND_OK;
}

int sensor_refresh(const char *name)
{
    sensor_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NODEV;
    return sample_once(s);
}

int sensor_get(const char *name, float *v, uint32_t *age_ms)
{
    if (name == NULL || v == NULL) return FND_E_INVAL;
    sensor_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NODEV;
    if (!s->has_sample) return FND_E_STATE;

    *v = s->value;
    if (age_ms != NULL) {
        uint32_t now = (uint32_t)osal_time_ms();
        *age_ms = (now >= s->last_ms) ? (now - s->last_ms) : 0u;
    }
    return FND_OK;
}

int sensor_subscribe(const char *name, sensor_cb_t cb, void *arg)
{
    if (name == NULL || cb == NULL) return FND_E_INVAL;
    sensor_slot_t *s = find_slot(name);
    if (s == NULL) return FND_E_NODEV;
    s->cb  = cb;
    s->arg = arg;
    return FND_OK;
}

uint32_t sensor_dump(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u) return 0u;

    char line[64];
    size_t need = 0;
    for (uint32_t i = 0; i < SENSOR_MAX; i++) {
        sensor_slot_t *s = &g_sensors[i];
        if (!s->used) continue;
        int n = snprintf(line, sizeof(line), "%s value=%.2f age=%ums\n",
                         s->name, (double)s->value,
                         (unsigned)(s->has_sample ? (uint32_t)(osal_time_ms() - s->last_ms) : 0u));
        if (n <= 0) return 0u;
        need += (size_t)n;
    }
    if (need + 1u > cap) return 0u;

    size_t off = 0;
    for (uint32_t i = 0; i < SENSOR_MAX; i++) {
        sensor_slot_t *s = &g_sensors[i];
        if (!s->used) continue;
        int n = snprintf(buf + off, cap - off, "%s value=%.2f age=%ums\n",
                         s->name, (double)s->value,
                         (unsigned)(s->has_sample ? (uint32_t)(osal_time_ms() - s->last_ms) : 0u));
        if (n <= 0 || (size_t)n >= cap - off) return 0u;
        off += (size_t)n;
    }
    buf[off] = '\0';
    return (uint32_t)off;
}

void sensor_reset(void)
{
    for (uint32_t i = 0; i < SENSOR_MAX; i++) {
        sensor_slot_t *s = &g_sensors[i];
        if (!s->used) continue;
#if EOS_SUB_RUNTIME
        if (s->timer != NULL) {
            (void)fnd_timer_stop(s->timer);
            (void)fnd_timer_destroy(s->timer);
        }
#endif
        if (s->dev != NULL) (void)fnd_devmgr_put(s->dev);
    }
    memset(g_sensors, 0, sizeof(g_sensors));
}

typedef struct {
    int (*register_sensor)(const char *, const char *, uint32_t, float, float, float);
    int (*refresh)(const char *);
    int (*get)(const char *, float *, uint32_t *);
    int (*subscribe)(const char *, sensor_cb_t, void *);
    uint32_t (*dump)(char *, size_t);
} sensor_svc_ops_t;

static const sensor_svc_ops_t g_sensor_ops = {
    sensor_register, sensor_refresh, sensor_get, sensor_subscribe, sensor_dump
};

int sensor_register_svc(void)
{
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = SA_ID_SENSOR;
    d.name       = "sensor";
    d.iface_type = "sensor_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_DEVICE;
    d.iface      = &g_sensor_ops;
    return samgr_register_ready(&d);
}
