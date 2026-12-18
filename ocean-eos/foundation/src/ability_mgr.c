/*
 * ability_mgr.c —— Ability 运行时（06）
 *
 * 状态机：IDLE → CREATED → RUNNING → STOPPED → RUNNING（可反复）
 *                                  ↘ FAILED（回调返回非 0，留错误码）
 *                                  ↘ DESTROYED（不可复活）
 *
 * A3（stop 后能重新 start）是"故障自恢复"的基础，由 tests/fnd 的
 * 1000 次启停用例验证，不靠人肉 review。
 *
 * V0.3 W1：增 FAILED 态 + 错误码留存 + dump。**只做"看得见"，不做框架**——
 * 失败隔离本来就由 start_all 的"继续循环"和 lifecycle 的"非早期失败不致命"
 * 实现了，这里补的是可观测性，不是控制流。
 */

#include <stdio.h>
#include <string.h>

#include "fnd_ability.h"
#include "kal.h"

static fnd_ability_t g_pool[FND_ABILITY_MAX];   /* 拷贝一份，避免指向栈上临时对象 */
static uint8_t       g_state[FND_ABILITY_MAX];
static int32_t       g_last_err[FND_ABILITY_MAX];  /* on_create/on_start 的原始 rc */
static uint8_t       g_used[FND_ABILITY_MAX];
static uint32_t      g_count;

static int name_eq(const char *a, const char *b)
{
    return (a != NULL && b != NULL && strcmp(a, b) == 0);
}

static int find_idx(const char *name)
{
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++) {
        if (g_used[i] && name_eq(g_pool[i].name, name)) return (int)i;
    }
    return -1;
}

int fnd_ability_register(const fnd_ability_t *ab)
{
    if (ab == NULL || ab->name == NULL) return FND_E_INVAL;
    if (ab->on_create == NULL || ab->on_start == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    if (find_idx(ab->name) >= 0) {
        osal_crit_exit(k);
        return FND_E_STATE;
    }
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++) {
        if (!g_used[i]) {
            g_pool[i]     = *ab;
            g_state[i]    = (uint8_t)FND_AB_IDLE;
            g_last_err[i] = 0;
            g_used[i]     = 1;
            g_count++;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_FULL;
}

int fnd_ability_start(const char *name)
{
    int i = find_idx(name);
    if (i < 0) return FND_E_NOOPS;

    if (g_state[i] == FND_AB_RUNNING) return FND_E_STATE;
    if (g_state[i] == FND_AB_DESTROYED) return FND_E_STATE;   /* A4：销毁后不得复活 */
    /* FAILED 不自动重试：先 stop() 落到 STOPPED 再起，避免重启风暴 */
    if (g_state[i] == FND_AB_FAILED) return FND_E_STATE;

    if (g_state[i] == FND_AB_IDLE) {
        int rc = g_pool[i].on_create();     /* A1：不得阻塞超过 10 ms */
        if (rc != 0) {
            g_state[i]    = (uint8_t)FND_AB_FAILED;
            g_last_err[i] = (int32_t)rc;
            return FND_E_STATE;
        }
        g_state[i] = (uint8_t)FND_AB_CREATED;
    }

    int rc = g_pool[i].on_start();          /* A2：之后才允许发布事件 */
    if (rc != 0) {
        g_state[i]    = (uint8_t)FND_AB_FAILED;   /* 停在 CREATED 会与"没启动"混淆 */
        g_last_err[i] = (int32_t)rc;
        return FND_E_STATE;
    }

    g_state[i]    = (uint8_t)FND_AB_RUNNING;
    g_last_err[i] = 0;
    return FND_OK;
}

int fnd_ability_stop(const char *name)
{
    int i = find_idx(name);
    if (i < 0) return FND_E_NOOPS;

    /* FAILED 也允许 stop：否则失败一次就再也回不到可启动状态。
     * on_stop 只在真正 RUNNING 时调，避免对"没起来"的东西做清理。 */
    if (g_state[i] != FND_AB_RUNNING && g_state[i] != FND_AB_FAILED) return FND_E_STATE;

    if (g_state[i] == FND_AB_RUNNING && g_pool[i].on_stop != NULL) g_pool[i].on_stop();
    g_state[i] = (uint8_t)FND_AB_STOPPED;
    return FND_OK;
}

int fnd_ability_start_all(void)
{
    int rc_all = FND_OK;
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++) {
        if (!g_used[i]) continue;
        int rc = fnd_ability_start(g_pool[i].name);
        if (rc != FND_OK && rc_all == FND_OK) rc_all = rc;
    }
    return rc_all;
}

void fnd_ability_destroy_all(void)
{
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++) {
        if (!g_used[i]) continue;
        if (g_state[i] == FND_AB_RUNNING && g_pool[i].on_stop != NULL)
            g_pool[i].on_stop();
        if (g_pool[i].on_destroy != NULL) g_pool[i].on_destroy();
        g_state[i] = (uint8_t)FND_AB_DESTROYED;
    }
}

int fnd_ability_state(const char *name, fnd_ab_state_t *out)
{
    if (out == NULL) return FND_E_INVAL;
    int i = find_idx(name);
    if (i < 0) return FND_E_NOOPS;
    *out = (fnd_ab_state_t)g_state[i];
    return FND_OK;
}

uint32_t fnd_ability_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_count;
    osal_crit_exit(k);
    return n;
}

uint32_t fnd_ability_running(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = 0;
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++)
        if (g_used[i] && g_state[i] == (uint8_t)FND_AB_RUNNING) n++;
    osal_crit_exit(k);
    return n;
}

void fnd_ability_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_pool, 0, sizeof(g_pool));
    memset(g_state, 0, sizeof(g_state));
    memset(g_last_err, 0, sizeof(g_last_err));
    memset(g_used, 0, sizeof(g_used));
    g_count = 0;
    osal_crit_exit(k);
}

const char *fnd_ability_state_name(fnd_ab_state_t st)
{
    switch (st) {
    case FND_AB_IDLE:      return "IDLE";
    case FND_AB_CREATED:   return "CREATED";
    case FND_AB_RUNNING:   return "RUNNING";
    case FND_AB_STOPPED:   return "STOPPED";
    case FND_AB_DESTROYED: return "DESTROYED";
    case FND_AB_FAILED:    return "FAILED";
    default:               return "?";
    }
}

int fnd_ability_last_err(const char *name, int32_t *out)
{
    if (out == NULL) return FND_E_INVAL;
    int i = find_idx(name);
    if (i < 0) return FND_E_NOOPS;
    *out = g_last_err[i];
    return FND_OK;
}

uint32_t fnd_ability_dump(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u) return 0u;

    /* 先算长度再写：cap 不足时宁可不写，也不要留半截文本让人误读 */
    size_t need = 0;
    char   line[64];
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++) {
        if (!g_used[i]) continue;
        int n = snprintf(line, sizeof(line), "%s %s err=%ld\n",
                         g_pool[i].name,
                         fnd_ability_state_name((fnd_ab_state_t)g_state[i]),
                         (long)g_last_err[i]);
        if (n <= 0) return 0u;
        need += (size_t)n;
    }
    if (need + 1u > cap) return 0u;

    size_t off = 0;
    for (uint8_t i = 0; i < FND_ABILITY_MAX; i++) {
        if (!g_used[i]) continue;
        int n = snprintf(buf + off, cap - off, "%s %s err=%ld\n",
                         g_pool[i].name,
                         fnd_ability_state_name((fnd_ab_state_t)g_state[i]),
                         (long)g_last_err[i]);
        if (n <= 0 || (size_t)n >= cap - off) return 0u;
        off += (size_t)n;
    }
    buf[off] = '\0';
    return (uint32_t)off;
}
