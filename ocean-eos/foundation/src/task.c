/*
 * task.c —— 统一线程预算
 *
 * 栈从静态池切：8 × 4 KB = 32 KB 的 BSS。这是有意的取舍——
 * 换来"任何时候都能回答：谁用了多少栈"，以及零动态分配。
 * 若某产品 RAM 紧张，把 FND_TASK_MAX 调小，而不是改成动态分配。
 */

#include <stdio.h>
#include <string.h>

#include "fnd_task.h"
#include "kal.h"

typedef struct {
    osal_thread_t th;
    const char   *owner;
    const char   *name;
    uint32_t      stack;
    uint8_t       used;
} slot_t;

static uint64_t g_tcb[FND_TASK_MAX][32];                                   /* 每任务控制块 */
static uint8_t  g_stacks[FND_TASK_MAX][FND_TASK_STACK_QUOTA] __attribute__((aligned(16)));
static slot_t   g_slots[FND_TASK_MAX];

int fnd_task_spawn(const fnd_task_cfg_t *cfg)
{
    if (cfg == NULL || cfg->fn == NULL) return FND_E_INVAL;
    if (cfg->prio >= OSAL_PRIO_MAX) return FND_E_INVAL;

    /* 栈配额（D-1 / V8-16）：请求超过配额明确拒绝，不允许"悄悄少给"。
     * 旧实现按配额取整返回成功 —— 调用方以为拿到了 8 KB，实际只有 4 KB，
     * 上板后是难查的溢出。 */
    uint32_t want = cfg->stack_bytes ? cfg->stack_bytes : FND_TASK_STACK_QUOTA;
    if (want > FND_TASK_STACK_QUOTA) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    int slot = -1;
    for (int i = 0; i < FND_TASK_MAX; i++) {
        if (!g_slots[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        osal_crit_exit(k);
        return FND_E_FULL;                 /* 已到 FND_TASK_MAX：说明任务划分有问题 */
    }
    g_slots[slot].used = 1;
    osal_crit_exit(k);

    osal_thread_cfg_t tcfg = {
        .name        = cfg->name,
        .fn          = cfg->fn,
        .arg         = cfg->arg,
        .stack_bytes = want,
        .prio        = cfg->prio,
        .flags       = 0,
    };

    osal_thread_t th;
    int rc = osal_thread_create_static(&th, &tcfg, g_stacks[slot], g_tcb[slot]);
    if (rc != OSAL_OK) {
        g_slots[slot].used = 0;
        return FND_E_STATE;
    }

    g_slots[slot].th    = th;
    g_slots[slot].owner = cfg->owner;
    g_slots[slot].name  = cfg->name;
    g_slots[slot].stack = want;
    return FND_OK;
}

uint32_t fnd_task_stack_total(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t total = 0;
    for (int i = 0; i < FND_TASK_MAX; i++)
        if (g_slots[i].used) total += g_slots[i].stack;
    osal_crit_exit(k);
    return total;
}

uint32_t fnd_task_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = 0;
    for (int i = 0; i < FND_TASK_MAX; i++) if (g_slots[i].used) n++;
    osal_crit_exit(k);
    return n;
}

uint32_t fnd_task_stack_of_owner(const char *owner)
{
    if (owner == NULL) return 0;

    osal_crit_key_t k = osal_crit_enter();
    uint32_t total = 0;
    for (int i = 0; i < FND_TASK_MAX; i++) {
        if (g_slots[i].used && g_slots[i].owner != NULL &&
            strcmp(g_slots[i].owner, owner) == 0)
            total += g_slots[i].stack;
    }
    osal_crit_exit(k);
    return total;
}

int fnd_task_get_stat(uint32_t idx, fnd_task_stat_t *out)
{
    if (out == NULL) return FND_E_INVAL;

    uint32_t k = 0;
    for (int i = 0; i < FND_TASK_MAX; i++) {
        if (!g_slots[i].used) continue;
        if (k != idx) { k++; continue; }

        memset(out, 0, sizeof(*out));
        out->name        = g_slots[i].name;
        out->owner       = g_slots[i].owner;
        out->stack_bytes = g_slots[i].stack;

        osal_thread_stat_t st;
        memset(&st, 0, sizeof(st));
        if (osal_thread_stat(g_slots[i].th, &st) == OSAL_OK) {
            out->measured       = 1u;
            out->stack_free_min = st.stack_free_min;
        }
        return FND_OK;
    }
    return FND_E_NOOPS;
}

uint32_t fnd_task_dump(char *buf, size_t cap)
{
    if (buf == NULL || cap == 0u) return 0u;

    char line[96];
    size_t need = 0;
    uint32_t n  = 0;

    for (int i = 0; i < FND_TASK_MAX; i++) {
        if (!g_slots[i].used) continue;

        osal_thread_stat_t st;
        int have = (osal_thread_stat(g_slots[i].th, &st) == OSAL_OK) ? 1 : 0;

        char freebuf[16];
        if (have) snprintf(freebuf, sizeof(freebuf), "%u", (unsigned)st.stack_free_min);
        else      snprintf(freebuf, sizeof(freebuf), "n/a");

        int w = snprintf(line, sizeof(line), "%s owner=%s stack=%u free=%s\n",
                         (g_slots[i].name != NULL) ? g_slots[i].name : "?",
                         (g_slots[i].owner != NULL) ? g_slots[i].owner : "-",
                         (unsigned)g_slots[i].stack, freebuf);
        if (w <= 0) return 0u;
        need += (size_t)w;
        n++;
    }
    if (n == 0u) {
        buf[0] = '\0';
        return 0u;
    }
    if (need + 1u > cap) return 0u;

    size_t off = 0;
    for (int i = 0; i < FND_TASK_MAX; i++) {
        if (!g_slots[i].used) continue;

        osal_thread_stat_t st;
        int have = (osal_thread_stat(g_slots[i].th, &st) == OSAL_OK) ? 1 : 0;

        char freebuf[16];
        if (have) snprintf(freebuf, sizeof(freebuf), "%u", (unsigned)st.stack_free_min);
        else      snprintf(freebuf, sizeof(freebuf), "n/a");

        int w = snprintf(buf + off, cap - off, "%s owner=%s stack=%u free=%s\n",
                         (g_slots[i].name != NULL) ? g_slots[i].name : "?",
                         (g_slots[i].owner != NULL) ? g_slots[i].owner : "-",
                         (unsigned)g_slots[i].stack, freebuf);
        if (w <= 0 || (size_t)w >= cap - off) return 0u;
        off += (size_t)w;
    }
    buf[off] = '\0';
    return (uint32_t)off;
}

void fnd_task_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_slots, 0, sizeof(g_slots));
    osal_crit_exit(k);
}
