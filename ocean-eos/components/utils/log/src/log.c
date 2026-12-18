/*
 * log.c —— 日志组件实现
 *
 * 结构：静态环形缓冲 + 一个互斥量 + 一个计数信号量 + 一个输出线程。
 * 不用 osal_queue 的原因：队列没有"挤掉最旧一条"的接口，而 WARN 的丢弃策略需要它。
 *
 * 关键约束：调用者最多被阻塞 10 ms。所有"可能很久"的操作（后端写出）
 * 都放在输出线程里，只有 ERROR 因为不能丢，才走同步旁路。
 */

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "log.h"

#include "fnd_task.h"
#include "samgr.h"
#include "kal.h"

/* ── 服务总线（V0.6 W6）：组件自描述接口，init 时登记 ── */
static const log_svc_t g_log_svc = {
    .init      = log_init,
    .set_level = log_set_level,
    .get_stat  = log_get_stat,
    .reset     = log_reset,
};

static uint8_t g_log_svc_inited;

static int log_svc_on_start(void *ctx)
{
    (void)ctx;
    if (g_log_svc_inited) return FND_OK;
    /* V0.9 D-7：编排路径由 samgr_run_stage(SERVICE) 调到这里，真正初始化在此 */
    if (log_init(LOG_LVL_INFO) != LOG_OK) return FND_E_STATE;
    g_log_svc_inited = 1u;
    return FND_OK;
}

static const samgr_ops_t g_log_svc_ops = { log_svc_on_start, NULL, NULL };

static const samgr_sa_desc_t g_log_svc_desc = {
    .id         = SA_ID_LOGR,
    .deps       = (const samgr_id_t[]){ SA_ID_BASE, 0 },    /* 排空线程用 fnd_task（base） */
    .name       = "log",
    .iface_type = LOG_SVC_IFACE,
    .stage      = (uint8_t)SAMGR_STAGE_SERVICE,
    .flags      = (uint8_t)SA_F_AUTO,   /* V0.9 D-7：迁 AUTO 编排（stage/deps 生效） */
    .ops        = &g_log_svc_ops,
    .iface      = &g_log_svc,
};

/* 只登记描述符（不初始化）：启动期由 app 在 run_stage 之前调用 */
int log_register(void)
{
    int rc = samgr_register(&g_log_svc_desc);
    return (rc == FND_OK || rc == FND_E_STATE) ? FND_OK : rc;
}

/* ─────────────────────────── 容量与状态 ─────────────────────────── */

typedef struct {
    uint8_t lvl;
    uint8_t len;
    char    text[LOG_MSG_MAX + 6];      /* +6 留给 "[E] " 这类前缀 */
} log_item_t;

static log_item_t g_ring[LOG_RING_DEPTH];

static osal_mutex_t g_lock;
static uint8_t      g_lock_mem[256];
static osal_mutex_t g_sink_lock;
static uint8_t      g_sink_lock_mem[256];
static osal_sem_t   g_sem;
static uint8_t      g_sem_mem[256];

static volatile uint32_t g_head, g_tail, g_count;

static volatile uint8_t g_ready;
static volatile uint8_t g_has_thread;
static log_level_t      g_min_level = LOG_LVL_INFO;
static log_sink_fn      g_sink;

static log_stat_t g_stat;

#define LOCK_MS 10u                     /* D5：写日志最多阻塞 10 ms */
#define SINK_MS 2u                      /* ERROR 旁路：最多忙等 2 ms */

/* ─────────────────────────── 内部 ─────────────────────────── */

static char lvl_char(uint8_t l)
{
    switch (l) {
    case LOG_LVL_ERROR: return 'E';
    case LOG_LVL_WARN:  return 'W';
    case LOG_LVL_INFO:  return 'I';
    default:            return 'D';
    }
}

/* 调用者必须已持有 g_lock */
static int ring_push_locked(const log_item_t *it)
{
    if (g_count >= LOG_RING_DEPTH) return -1;
    g_ring[g_tail] = *it;
    g_tail = (g_tail + 1u) % LOG_RING_DEPTH;
    g_count++;
    return 0;
}

/* 挤掉最旧的一条（WARN 用）；返回值表示是否挤成功 */
static int ring_evict_locked(void)
{
    if (g_count == 0u) return -1;
    g_head = (g_head + 1u) % LOG_RING_DEPTH;
    g_count--;
    g_stat.evicted++;
    return 0;
}

/* 调用者必须已持有 g_lock */
static int ring_pop_locked(log_item_t *out)
{
    if (g_count == 0u) return -1;
    *out = g_ring[g_head];
    g_head = (g_head + 1u) % LOG_RING_DEPTH;
    g_count--;
    return 0;
}

static void sink_write(const char *buf, size_t len)
{
    if (g_sink == NULL) return;
    /* 后端可能被多个上下文调用；用独立锁保护，避免与主锁互相等待 */
    if (osal_mutex_lock(g_sink_lock, SINK_MS * 1000u) == OSAL_OK) {
        (void)g_sink(buf, len);
        (void)osal_mutex_unlock(g_sink_lock);
    }
}

static void drain_thread(void *arg)
{
    (void)arg;
    log_item_t it;

    for (;;) {
        if (osal_sem_wait(g_sem, OSAL_WAIT_FOREVER) != OSAL_OK) continue;

        for (;;) {
            (void)osal_mutex_lock(g_lock, OSAL_WAIT_FOREVER);
            int got = (ring_pop_locked(&it) == 0) ? 1 : 0;
            (void)osal_mutex_unlock(g_lock);
            if (!got) break;

            size_t n = (size_t)it.len;
            if (n > sizeof(it.text)) n = sizeof(it.text);
            sink_write(it.text, n);
        }
    }
}

/* ─────────────────────────── 对外 ─────────────────────────── */

int log_init_ex(log_level_t min_level, uint8_t start_thread)
{
    if (g_ready) return LOG_OK;

    g_min_level = min_level;
    g_head = g_tail = g_count = 0;
    memset(&g_stat, 0, sizeof(g_stat));

    if (osal_mutex_create_static(&g_lock, "log", g_lock_mem) != OSAL_OK) return LOG_E_STATE;
    if (osal_mutex_create_static(&g_sink_lock, "log_sink", g_sink_lock_mem) != OSAL_OK)
        return LOG_E_STATE;
    if (osal_sem_create_static(&g_sem, "log_sem", 0, LOG_RING_DEPTH, g_sem_mem) != OSAL_OK)
        return LOG_E_STATE;

    if (start_thread) {
        const fnd_task_cfg_t cfg = {
            .name = "log", .fn = drain_thread, .arg = NULL,
            .stack_bytes = 3072, .prio = 2, .owner = "log",
        };
        if (fnd_task_spawn(&cfg) != FND_OK) return LOG_E_STATE;
        g_has_thread = 1;
    }

    g_ready = 1;

    /* V0.4 W0：接管 HDF 日志。必须放在 g_ready = 1 之后 ——
       早于它就注入的话，启动期（probe 之前）的 HDF 日志会撞进未初始化的环，
       log_write 直接返回 LOG_E_STATE 并丢条，表现是"板上 probe 日志时有时无"。 */
    log_attach_hdf();

    /* V0.9 D-7：编排路径由 run_stage→on_start 负责；直接调 init 时按旧语义“init 后即
       READY”（register_ready 直接置 READY，不遍历 deps —— 单测/组件直调等未走完整
       启动序列的调用方与 V0.8 行为一致）。重复登记返回 E_STATE，忽略。 */
    g_log_svc_inited = 1u;
    (void)samgr_register_ready(&g_log_svc_desc);

    return LOG_OK;
}

int log_init(log_level_t min_level)
{
    return log_init_ex(min_level, 1);
}

void log_set_level(log_level_t min_level)
{
    g_min_level = min_level;
}

log_level_t log_get_level(void)
{
    return g_min_level;
}

void log_set_sink(log_sink_fn fn)
{
    g_sink = fn;
}

void log_flush(void)
{
    if (!g_ready) return;

    log_item_t it;
    for (;;) {
        (void)osal_mutex_lock(g_lock, OSAL_WAIT_FOREVER);
        int got = (ring_pop_locked(&it) == 0) ? 1 : 0;
        (void)osal_mutex_unlock(g_lock);
        if (!got) break;

        size_t n = (size_t)it.len;
        if (n > sizeof(it.text)) n = sizeof(it.text);
        sink_write(it.text, n);
    }
}

int log_write(log_level_t lvl, const char *tag, const char *fmt, ...)
{
    if (!g_ready || fmt == NULL) return LOG_E_STATE;
    if (lvl == LOG_LVL_NONE || lvl > g_min_level) return LOG_OK;   /* 被级别过滤，不算丢 */

    /* 1. 格式化到栈上，不碰堆 */
    log_item_t it;
    memset(&it, 0, sizeof(it));
    it.lvl = (uint8_t)lvl;

    int p = snprintf(it.text, sizeof(it.text), "[%c]%s%s ",
                     lvl_char((uint8_t)lvl),
                     (tag != NULL) ? tag : "?",
                     (tag != NULL) ? ":" : "");

    va_list ap;
    va_start(ap, fmt);
    int body = vsnprintf(it.text + ((p > 0) ? p : 0),
                         sizeof(it.text) - ((p > 0) ? (size_t)p : 0u),
                         fmt, ap);
    va_end(ap);

    size_t used = ((p > 0) ? (size_t)p : 0u);
    if (body > 0) used += (size_t)body;

    /* 截断时必须给「换行 + NUL」留两个字节。
       之前只留了一个，导致被截断的那条日志没有换行——输出会粘在下一行前面，
       而且这个 bug 只在超长消息时出现，正常日志完全看不出来。 */
    const size_t cap = sizeof(it.text);
    if (used > cap - 2u) used = cap - 2u;

    it.text[used++] = '\n';
    it.text[used]   = '\0';
    it.len = (uint8_t)used;

    /* 2. 入队，最多等 10 ms */
    int locked = (osal_mutex_lock(g_lock, LOCK_MS * 1000u) == OSAL_OK);

    if (locked) {
        /* 2a. DEBUG 提前让路：水位 >= 75% 就不入队 */
        if (lvl == LOG_LVL_DEBUG && (g_count * 4u) >= (LOG_RING_DEPTH * 3u)) {
            (void)osal_mutex_unlock(g_lock);
            g_stat.dropped_debug++;
            return LOG_E_NOMEM;
        }

        if (ring_push_locked(&it) == 0) {
            (void)osal_mutex_unlock(g_lock);
            g_stat.total++;
            (void)osal_sem_post(g_sem);
            return LOG_OK;
        }

        /* 2b. 满了：WARN 挤最旧，其余丢弃 */
        if (lvl == LOG_LVL_WARN && ring_evict_locked() == 0 && ring_push_locked(&it) == 0) {
            (void)osal_mutex_unlock(g_lock);
            g_stat.total++;
            (void)osal_sem_post(g_sem);
            return LOG_OK;
        }
        (void)osal_mutex_unlock(g_lock);

        if (lvl == LOG_LVL_WARN)  g_stat.dropped_warn++;
        else if (lvl == LOG_LVL_INFO) g_stat.dropped_info++;
        else g_stat.dropped_debug++;
        /* ERROR 不能在这里丢，落到下面的旁路 */
    }

    /* 3. ERROR 旁路：队列满或拿不到锁，同步直写 */
    if (lvl == LOG_LVL_ERROR) {
        if (g_sink != NULL) {
            sink_write(it.text, it.len);
            g_stat.total++;
        } else {
            g_stat.fatal++;            /* 后端都没有，只能计数 */
        }
        return LOG_OK;
    }

    if (!locked) {
        /* 非 ERROR 且拿不到锁：按原级别计一次丢弃 */
        if (lvl == LOG_LVL_WARN) g_stat.dropped_warn++;
        else if (lvl == LOG_LVL_INFO) g_stat.dropped_info++;
        else g_stat.dropped_debug++;
    }
    return LOG_E_NOMEM;
}

void log_get_stat(log_stat_t *out)
{
    if (out == NULL) return;
    *out = g_stat;
    out->now = g_count;
}

void log_reset(void)
{
    if (!g_ready) return;

    (void)osal_mutex_lock(g_lock, OSAL_WAIT_FOREVER);
    g_head = g_tail = g_count = 0;
    memset(&g_stat, 0, sizeof(g_stat));
    (void)osal_mutex_unlock(g_lock);
}
