/*
 * want.c —— 意图：同步点名（want_send）+ 异步队列（want_post）
 *
 * 关键约束（13 §13.5 ③ / §9.3 E-3/E-4）：
 *   W1 一个 action 一个 handler（重复注册 E_STATE）
 *   W3 队列满返回 FND_E_NOMEM，不阻塞调用方
 *   W4 handler 内再 want_send 限深度 2
 *
 * 异步执行载体：单个框架工作线程（fnd_task_spawn，owner=framework，prio=4）。
 * 慢 handler 会堵住后续 post —— 这是单工作队列的已知取舍，写进 13 §13.5 ③；
 * 需要隔离时把重活拆到各自模块线程，不要靠加第二套 want。
 */

#include <string.h>

#include "want.h"
#include "fnd_err.h"
#include "fnd_task.h"
#include "kal.h"

typedef struct {
    const char    *action;      /* 指向调用方静态字符串（@pre 见 want.h） */
    want_handler_t fn;
    void          *ctx;
    uint8_t        used;
} route_t;

static route_t g_routes[FRAMEWORK_WANT_MAX];
static uint8_t  g_depth;

#if FRAMEWORK_WANT_Q > 0
typedef struct {
    want_handler_t fn;
    void          *ctx;
    uint16_t       param_len;
    uint8_t        flags;
    uint8_t        pad;
    char           action[FRAMEWORK_WANT_ACTION_MAX];
    uint8_t        param[FRAMEWORK_WANT_PARAM_MAX];
} want_item_t;

static osal_queue_t g_q;
static uint8_t      g_q_mem[640];
static volatile uint8_t g_inited;

static void want_worker(void *arg)
{
    (void)arg;
    want_item_t it;
    for (;;) {
        if (osal_queue_get(g_q, &it, OSAL_WAIT_FOREVER) != OSAL_OK)
            continue;
        if (it.fn == NULL) continue;
        want_t w;
        w.action    = it.action;
        w.target    = NULL;
        w.param     = (it.param_len > 0u) ? (const void *)it.param : NULL;
        w.param_len = it.param_len;
        w.flags     = it.flags;
        (void)it.fn(&w, it.ctx);
    }
}

static int want_queue_init(void)
{
    if (g_inited) return FND_OK;
    if (osal_queue_create_static(&g_q, "fnd_want", sizeof(want_item_t),
                                 FRAMEWORK_WANT_Q, g_q_mem) != OSAL_OK)
        return FND_E_STATE;

    static const fnd_task_cfg_t cfg = {
        .name = "fnd_want", .fn = want_worker, .arg = NULL,
        .stack_bytes = 4096, .prio = 4, .owner = "framework",
    };
    if (fnd_task_spawn(&cfg) != FND_OK) return FND_E_STATE;
    g_inited = 1;
    return FND_OK;
}
#endif /* FRAMEWORK_WANT_Q > 0 */

static int action_ok(const char *action)
{
    if (action == NULL || action[0] == '\0') return 0;
    return (strlen(action) < FRAMEWORK_WANT_ACTION_MAX) ? 1 : 0;
}

int want_register(const char *action, want_handler_t fn, void *ctx)
{
    if (!action_ok(action) || fn == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < FRAMEWORK_WANT_MAX; i++) {
        if (g_routes[i].used && strcmp(g_routes[i].action, action) == 0) {
            osal_crit_exit(k);
            return FND_E_STATE;          /* W1：重复注册 */
        }
    }
    for (uint32_t i = 0; i < FRAMEWORK_WANT_MAX; i++) {
        if (!g_routes[i].used) {
            g_routes[i].action = action;
            g_routes[i].fn   = fn;
            g_routes[i].ctx  = ctx;
            g_routes[i].used = 1;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_FULL;
}

int want_unregister(const char *action, want_handler_t fn)
{
    if (!action_ok(action) || fn == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < FRAMEWORK_WANT_MAX; i++) {
        if (g_routes[i].used && g_routes[i].fn == fn &&
            strcmp(g_routes[i].action, action) == 0) {
            g_routes[i].used   = 0;
            g_routes[i].action = NULL;
            g_routes[i].fn     = NULL;
            g_routes[i].ctx    = NULL;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_NOOPS;
}

static int route_lookup(const char *action, want_handler_t *fn, void **ctx)
{
    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < FRAMEWORK_WANT_MAX; i++) {
        if (g_routes[i].used && strcmp(g_routes[i].action, action) == 0) {
            if (fn != NULL)  *fn  = g_routes[i].fn;
            if (ctx != NULL) *ctx = g_routes[i].ctx;
            osal_crit_exit(k);
            return 1;
        }
    }
    osal_crit_exit(k);
    return 0;
}

int want_send(const want_t *w)
{
    if (w == NULL || !action_ok(w->action)) return FND_E_INVAL;
    if (w->param_len > FRAMEWORK_WANT_PARAM_MAX) return FND_E_INVAL;
    if (w->param_len > 0u && w->param == NULL) return FND_E_INVAL;

    want_handler_t fn = NULL;
    void *ctx = NULL;
    if (!route_lookup(w->action, &fn, &ctx)) return FND_E_NODEV;
    if (fn == NULL) return FND_E_NODEV;

    if (g_depth >= 2u) return FND_E_STATE;     /* W4：嵌套限深 2 */
    g_depth++;
    int rc = fn(w, ctx);
    g_depth--;
    return rc;
}

int want_post(const want_t *w)
{
    if (w == NULL || !action_ok(w->action)) return FND_E_INVAL;
    if (w->param_len > FRAMEWORK_WANT_PARAM_MAX) return FND_E_INVAL;
    if (w->param_len > 0u && w->param == NULL) return FND_E_INVAL;

#if FRAMEWORK_WANT_Q > 0
    int in_isr = (int)osal_in_isr();
    if (!g_inited) {
        if (in_isr) return FND_E_STATE;        /* ISR 里不能建队列/线程 */
        int irc = want_queue_init();
        if (irc != FND_OK) return irc;
    }

    want_handler_t fn = NULL;
    void *ctx = NULL;
    if (!route_lookup(w->action, &fn, &ctx)) return FND_E_NODEV;

    want_item_t it;
    memset(&it, 0, sizeof(it));
    it.fn        = fn;
    it.ctx       = ctx;
    it.param_len = w->param_len;
    it.flags     = w->flags;
    memcpy(it.action, w->action, strlen(w->action) + 1u);
    if (w->param_len > 0u) memcpy(it.param, w->param, w->param_len);

    int rc = in_isr ? osal_queue_put_from_isr(g_q, &it)
                    : osal_queue_put(g_q, &it, 0);
    return (rc == OSAL_OK) ? FND_OK : FND_E_NOMEM;
#else
    return FND_E_UNSUP;                         /* 队列深度 0：未编 want_post */
#endif
}

uint32_t want_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = 0;
    for (uint32_t i = 0; i < FRAMEWORK_WANT_MAX; i++)
        if (g_routes[i].used) n++;
    osal_crit_exit(k);
    return n;
}

uint32_t want_pending(void)
{
#if FRAMEWORK_WANT_Q > 0
    return g_inited ? osal_queue_count(g_q) : 0u;
#else
    return 0u;
#endif
}

void want_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_routes, 0, sizeof(g_routes));
    g_depth = 0;
    osal_crit_exit(k);
#if FRAMEWORK_WANT_Q > 0
    if (g_inited) (void)osal_queue_reset(g_q);
#endif
}
