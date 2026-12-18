/*
 * config.c —— 类型化配置（内存表 + 可选持久化钩子）
 *
 * 默认值集中在代码里的注册调用，便于审计："这个产品实际改过哪几项"一眼能答。
 * 落盘由组件（kv）通过钩子注入，本文件不认识 kv（方向见 fnd_config.h）。
 */

#include <string.h>

#include "fnd_config.h"
#include "kal.h"

#define KEY_MAX 24

typedef struct {
    char     key[KEY_MAX];
    uint8_t  is_str;
    uint32_t u;
    char     s[FND_CONFIG_STR_MAX];
    uint8_t  used;
    uint8_t  has_val;      /* 是否已有确定值（区分"未设置"与"值为 0"） */
} entry_t;

static entry_t  g_cfg[FND_CONFIG_MAX];
static uint32_t g_cfg_count;

/* 持久化钩子：只存函数指针，不认识 kv */
static fnd_config_persist_get_fn g_pget;
static fnd_config_persist_set_fn g_pset;

/* ─────────────────────────── 表操作（调用方持锁）─────────────────────────── */

static entry_t *find(const char *key)
{
    if (key == NULL) return NULL;
    for (uint32_t i = 0; i < FND_CONFIG_MAX; i++)
        if (g_cfg[i].used && strcmp(g_cfg[i].key, key) == 0) return &g_cfg[i];
    return NULL;
}

static entry_t *find_or_add(const char *key)
{
    entry_t *e = find(key);
    if (e != NULL) return e;
    if (key == NULL || strlen(key) >= KEY_MAX) return NULL;

    for (uint32_t i = 0; i < FND_CONFIG_MAX; i++) {
        if (g_cfg[i].used) continue;
        g_cfg[i].used    = 1;
        g_cfg[i].is_str  = 0;
        g_cfg[i].u       = 0;
        g_cfg[i].s[0]    = '\0';
        g_cfg[i].has_val = 0;
        memcpy(g_cfg[i].key, key, strlen(key) + 1u);
        g_cfg_count++;
        return &g_cfg[i];
    }
    return NULL;                    /* 表满：FND_CONFIG_MAX 需要调大 */
}

static void put_u32(entry_t *e, uint32_t v)
{
    e->u = v;
    e->is_str  = 0;
    e->has_val = 1;
}

static void put_str(entry_t *e, const char *v)
{
    if (v != NULL) {
        strncpy(e->s, v, sizeof(e->s) - 1);
        e->s[sizeof(e->s) - 1] = '\0';
    }
    e->is_str  = 1;
    e->has_val = 1;
}

/* 锁内取/建条目。成功时把锁交给调用方，失败时锁已释放并返回 NULL。
 * 六处 API 的"加锁 → find_or_add → 判空 → 退锁"因此只写一次。 */
static entry_t *entry_locked(const char *key, osal_crit_key_t *k)
{
    *k = osal_crit_enter();
    entry_t *e = find_or_add(key);
    if (e == NULL) osal_crit_exit(*k);
    return e;
}

/* ─────────────────── 持久化编解码 ───────────────────
 * 不带前缀就分不清数值 32 与字符串 "32"——kv 本身没有类型信息。
 */
static int enc_u32(char *buf, size_t len, uint32_t v)
{
    char tmp[10];
    int  n = 0;

    if (buf == NULL || len < 4) return -1;
    do { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; } while (v != 0u && n < (int)sizeof(tmp));
    if ((size_t)n + 3u > len) return -1;

    buf[0] = 'u';
    buf[1] = ':';
    for (int i = 0; i < n; i++) buf[2 + i] = tmp[n - 1 - i];
    buf[2 + n] = '\0';
    return 0;
}

static int dec_u32(const char *s, uint32_t *out)
{
    uint32_t v = 0;

    if (s == NULL || out == NULL || s[0] != 'u' || s[1] != ':') return -1;
    s += 2;
    if (*s == '\0') return -1;
    for (; *s != '\0'; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10u + (uint32_t)(*s - '0');
    }
    *out = v;
    return 0;
}

static int enc_str(char *buf, size_t len, const char *v)
{
    size_t n = strlen(v);

    if (buf == NULL || n + 3u > len) return -1;    /* 2 字节前缀 + '\0' */
    buf[0] = 's';
    buf[1] = ':';
    memcpy(buf + 2, v, n + 1u);
    return 0;
}

static int dec_str(const char *s, char *buf, size_t len)
{
    if (s == NULL || buf == NULL || len == 0) return -1;
    if (s[0] != 's' || s[1] != ':') return -1;
    strncpy(buf, s + 2, len - 1);
    buf[len - 1] = '\0';
    return 0;
}

/* ─────────────────────────── 钩子 ─────────────────────────── */

/* 临界区内只拷指针，回调一律在锁外调用（Flash 擦写是毫秒级） */
static void hooks(fnd_config_persist_get_fn *g, fnd_config_persist_set_fn *s)
{
    osal_crit_key_t k = osal_crit_enter();
    if (g != NULL) *g = g_pget;
    if (s != NULL) *s = g_pset;
    osal_crit_exit(k);
}

void fnd_config_set_persist(fnd_config_persist_get_fn get, fnd_config_persist_set_fn set)
{
    osal_crit_key_t k = osal_crit_enter();
    g_pget = get;
    g_pset = set;
    osal_crit_exit(k);
}

int fnd_config_has_persist(void)
{
    fnd_config_persist_get_fn g = NULL;
    fnd_config_persist_set_fn s = NULL;
    hooks(&g, &s);
    return (g != NULL && s != NULL) ? 1 : 0;
}

/* 落盘失败不回滚内存值：本次运行仍以内存为准，只是"下次上电回到旧值"。
 * 宁可不持久，也不要让 set 失败。 */
static void persist_put(const char *key, const char *val)
{
    fnd_config_persist_set_fn s = NULL;
    hooks(NULL, &s);
    if (s != NULL) (void)s(key, val);
}

static int persist_load(const char *key, char *buf, size_t len)
{
    fnd_config_persist_get_fn g = NULL;
    hooks(&g, NULL);
    if (g == NULL) return -1;
    return g(key, buf, len);
}

static int load_u32(const char *key, uint32_t *out)
{
    char enc[FND_CONFIG_STR_MAX];
    return (persist_load(key, enc, sizeof(enc)) == 0) ? dec_u32(enc, out) : -1;
}

static int load_str(const char *key, char *buf, size_t len)
{
    char enc[FND_CONFIG_STR_MAX];
    return (persist_load(key, enc, sizeof(enc)) == 0) ? dec_str(enc, buf, len) : -1;
}

/* ─────────────────────────── 对外 API ─────────────────────────── */

int fnd_config_default_u32(const char *key, uint32_t def)
{
    osal_crit_key_t k;
    entry_t *e = entry_locked(key, &k);
    if (e == NULL) return FND_E_NOMEM;
    if (!e->has_val) put_u32(e, def);
    osal_crit_exit(k);
    return FND_OK;
}

int fnd_config_default_str(const char *key, const char *def)
{
    osal_crit_key_t k;
    entry_t *e = entry_locked(key, &k);
    if (e == NULL) return FND_E_NOMEM;
    if (!e->has_val) put_str(e, def);
    osal_crit_exit(k);
    return FND_OK;
}

int fnd_config_get_u32(const char *key, uint32_t *out, uint32_t def)
{
    if (out == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    entry_t *e = find(key);
    if (e != NULL && e->has_val) {
        *out = e->u;
        osal_crit_exit(k);
        return FND_OK;
    }
    osal_crit_exit(k);

    /* 未命中：先问持久层（Flash 读慢，不能进临界区），失败再退回默认值 */
    uint32_t v = def;
    (void)load_u32(key, &v);

    k = osal_crit_enter();
    e = find_or_add(key);
    if (e == NULL) { osal_crit_exit(k); return FND_E_NOMEM; }
    if (!e->has_val) put_u32(e, v);
    *out = e->u;
    osal_crit_exit(k);
    return FND_OK;
}

int fnd_config_get_str(const char *key, char *buf, size_t len, const char *def)
{
    if (buf == NULL || len == 0) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    entry_t *e = find(key);
    if (e != NULL && e->has_val) {
        strncpy(buf, e->s, len - 1);
        buf[len - 1] = '\0';
        osal_crit_exit(k);
        return FND_OK;
    }
    osal_crit_exit(k);

    char pv[FND_CONFIG_STR_MAX];
    int  hit = (load_str(key, pv, sizeof(pv)) == 0);

    k = osal_crit_enter();
    e = find_or_add(key);
    if (e == NULL) { osal_crit_exit(k); return FND_E_NOMEM; }
    if (!e->has_val) put_str(e, hit ? pv : def);
    strncpy(buf, e->s, len - 1);
    buf[len - 1] = '\0';
    osal_crit_exit(k);
    return FND_OK;
}

int fnd_config_set_u32(const char *key, uint32_t v)
{
    osal_crit_key_t k;
    entry_t *e = entry_locked(key, &k);
    if (e == NULL) return FND_E_NOMEM;
    put_u32(e, v);
    osal_crit_exit(k);

    char enc[16];
    if (enc_u32(enc, sizeof(enc), v) == 0) persist_put(key, enc);
    return FND_OK;
}

int fnd_config_set_str(const char *key, const char *v)
{
    if (v == NULL) return FND_E_INVAL;

    osal_crit_key_t k;
    entry_t *e = entry_locked(key, &k);
    if (e == NULL) return FND_E_NOMEM;
    put_str(e, v);
    osal_crit_exit(k);

    char enc[FND_CONFIG_STR_MAX + 2];
    if (enc_str(enc, sizeof(enc), v) == 0) persist_put(key, enc);
    return FND_OK;
}

uint32_t fnd_config_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_cfg_count;
    osal_crit_exit(k);
    return n;
}

uint32_t fnd_config_capacity(void) { return FND_CONFIG_MAX; }

void fnd_config_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(g_cfg, 0, sizeof(g_cfg));
    g_cfg_count = 0;
    osal_crit_exit(k);
}
