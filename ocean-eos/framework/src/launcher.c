/*
 * launcher.c —— 启动编排：按 priority 拉起 / 失败隔离 / DEGRADED / restart / stats
 *
 * 状态真值在 app_model.c（单一来源）；本层只做排序、聚合与诊断输出。
 * 明确不做「App 间静态依赖表」：requires 是设备角色，不是 App 依赖（06 §6.6）。
 */

#include <stdio.h>
#include <string.h>

#include "launcher.h"
#include "fnd_app.h"
#include "fnd_boot.h"
#include "fnd_err.h"

#define LAUNCHER_MAX 16u

static launcher_state_t map_state(fnd_app_state_t st)
{
    switch (st) {
    case FND_APP_STARTED:  return LAUNCHER_RUNNING;
    case FND_APP_DEGRADED: return LAUNCHER_DEGRADED;
    case FND_APP_FAILED:   return LAUNCHER_FAILED;
    default:               return LAUNCHER_STOPPED;
    }
}

const char *launcher_state_name(launcher_state_t st)
{
    switch (st) {
    case LAUNCHER_RUNNING:  return "RUNNING";
    case LAUNCHER_DEGRADED: return "DEGRADED";
    case LAUNCHER_FAILED:   return "FAILED";
    case LAUNCHER_STOPPED:  return "STOPPED";
    default:                return "?";
    }
}

int launcher_start_all(void)
{
    if (fnd_app_count() == 0u) return FND_E_NOMEM;

    (void)fnd_app_start_all();

    launcher_stats_t st;
    launcher_stats(&st);
    fnd_printf("[app] 启动 %u/%u 失败 %u 降级 %u\n",
               (unsigned)st.launched, (unsigned)st.total,
               (unsigned)st.failed, (unsigned)st.degraded);
    return (st.launched == 0u) ? FND_E_STATE : FND_OK;
}

void launcher_stop_all(void)
{
    fnd_app_info_t info;
    const char    *names[LAUNCHER_MAX];
    uint8_t        prio[LAUNCHER_MAX];
    uint32_t       n = 0;

    for (uint32_t i = 0; i < LAUNCHER_MAX; i++) {
        if (fnd_app_info_at(i, &info) != FND_OK) break;
        names[n] = info.name;
        prio[n]  = info.priority;
        n++;
    }

    /* 停止顺序 = 启动顺序（priority 降序）的逆序：priority 小的先停 */
    for (uint32_t a = 1; a < n; a++) {
        const char *kn = names[a];
        uint8_t     kp = prio[a];
        int32_t j = (int32_t)a - 1;
        while (j >= 0 && prio[j] > kp) {
            names[j + 1] = names[j];
            prio[j + 1]  = prio[j];
            j--;
        }
        names[j + 1] = kn;
        prio[j + 1]  = kp;
    }
    for (uint32_t i = 0; i < n; i++) (void)fnd_app_stop_one(names[i]);
}

int launcher_restart(const char *app_name)
{
    if (app_name == NULL) return FND_E_INVAL;

    fnd_app_info_t info;
    int found = 0;
    for (uint32_t i = 0; i < LAUNCHER_MAX; i++) {
        if (fnd_app_info_at(i, &info) != FND_OK) break;
        if (strcmp(info.name, app_name) == 0) { found = 1; break; }
    }
    if (!found) return FND_E_NOOPS;

    (void)fnd_app_stop_one(app_name);
    (void)fnd_app_destroy_one(app_name);
    return fnd_app_start_one(app_name);
}

int launcher_app_state(const char *app_name, launcher_state_t *out)
{
    if (app_name == NULL || out == NULL) return FND_E_INVAL;
    fnd_app_state_t st;
    int rc = fnd_app_state(app_name, &st);
    if (rc != FND_OK) return rc;
    *out = map_state(st);
    return FND_OK;
}

void launcher_stats(launcher_stats_t *out)
{
    if (out == NULL) return;
    out->total    = 0;
    out->launched = 0;
    out->failed   = 0;
    out->degraded = 0;

    fnd_app_info_t info;
    for (uint32_t i = 0; i < LAUNCHER_MAX; i++) {
        if (fnd_app_info_at(i, &info) != FND_OK) break;
        out->total++;
        launcher_state_t ls = map_state(info.state);
        if (ls == LAUNCHER_RUNNING || ls == LAUNCHER_DEGRADED) out->launched++;
        if (ls == LAUNCHER_DEGRADED) out->degraded++;
        if (ls == LAUNCHER_FAILED)   out->failed++;
    }
}

int launcher_dump(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u) return 0;

    fnd_app_info_t info;
    char line[96];
    uint32_t n = 0;

    /* V0.9 三性 / V9-6：先一遍算 App 数与正文所需字节，dump 首行带启动耗时与 App 数。 */
    size_t body = 0;
    for (uint32_t i = 0; i < LAUNCHER_MAX; i++) {
        if (fnd_app_info_at(i, &info) != FND_OK) break;
        int w = snprintf(line, sizeof(line), "%s %s requires=%u/%u\n",
                         info.name,
                         launcher_state_name(map_state(info.state)),
                         (unsigned)info.requires_ok, (unsigned)info.requires_total);
        if (w <= 0) return 0;
        body += (size_t)w;
        n++;
    }

    char head[48];
    int hw = snprintf(head, sizeof(head), "boot_ms=%u apps=%u\n",
                      (unsigned)fnd_boot_elapsed_ms(), (unsigned)n);
    if (hw <= 0 || (size_t)hw >= sizeof(head)) return 0;
    size_t need = (size_t)hw + body;
    if (need + 1u > cap) return 0;

    size_t off = 0;
    (void)snprintf(buf, cap, "%s", head);
    off = (size_t)hw;
    for (uint32_t i = 0; i < n; i++) {
        if (fnd_app_info_at(i, &info) != FND_OK) return 0;   /* 两遍期间表变了：不写半截 */
        int w = snprintf(buf + off, cap - off, "%s %s requires=%u/%u\n",
                         info.name,
                         launcher_state_name(map_state(info.state)),
                         (unsigned)info.requires_ok, (unsigned)info.requires_total);
        if (w <= 0 || (size_t)w >= cap - off) return 0;
        off += (size_t)w;
    }
    buf[off] = '\0';
    return (int)off;
}
