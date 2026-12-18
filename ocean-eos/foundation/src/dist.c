/*
 * dist.c —— 分布式子系统实现（软总线 + KV 同步 + 跨节点触发）
 *
 * 三条实现纪律：
 *   1. 零动态分配：KV 表 64 条、触发表 8 条，全是静态数组
 *   2. 未注入链路时明确失败（FND_E_STATE），不假装成功
 *   3. dist_on_frame 可能在中断里被调 —— 只做临界区内的表更新与回调派发，
 *      不分配、不加锁、不阻塞。触发回调的 ISR 安全性由注册方负责
 */

#include <string.h>

#include "eos_subsys.h"
#include "dist.h"
#include "samgr.h"
#include "kal.h"
#if EOS_SUB_RUNTIME
#include "fnd_config.h"
#endif

/* 帧头长度由 dist.h 给出（DIST_HDR_SIZE）—— 它是线格式契约，不是实现细节。
 * 这里不再重复定义：以前两处各写一个 8，改 seq 位宽时只改一处就会对不上。 */

typedef struct {
    char     key[DIST_KEY_MAX];
    uint32_t val;
    uint32_t seq;        /* 写入者的 Lamport 时间戳，LWW 主键（32 位，见 dist.h） */
    uint8_t  node;       /* 写入者节点号：seq 相同时的确定性裁决位 */
    uint8_t  used;
} kv_entry_t;

typedef struct {
    uint16_t        id;
    dist_trigger_fn fn;
    uint8_t         used;
} trig_entry_t;

static dist_link_send_fn g_link;

/* Lamport 逻辑时钟。
 *
 * 为什么不是"各自从 1 自增的全局序号"：两个节点各自计数，A 的 100 与 B 的 5
 * 落在同一个比较空间里，B 的新写入会被 A 的旧值永久压住 —— 而且 B 之后每次写
 * 仍然是小序号，永远赢不回来。这是回环单测看不出来、两节点一跑就错的那类 bug。
 *
 * Lamport 规则：
 *   ① 本地写入：clock++，用新值作时间戳
 *   ② 收到远端帧：clock = max(clock, remote)；此后本地写入必然大于它见过的所有值
 * 于是"因果上更晚的写入，时间戳一定更大"，跨节点才成立。
 *
 * 代价：任何节点只要收到过对端一次，本地时钟就会被抬到对端水平，这正是不回退的前提。
 *
 * 位宽：32 位（原 16 位）。16 位在 65536 次写入后回绕，按 2 秒一次算只要 36 小时——
 * 回绕后本地时间戳小于对端记住的旧值，那条 key 就再也改不动。详见 dist.h 的说明。 */
static uint32_t g_clock = 1u;
#if EOS_SUB_RUNTIME
#define DIST_CLOCK_KEY "dist.clock"
static uint8_t  g_clock_loaded;
#endif

/* 本节点号。默认 0；两节点联调时必须显式设成不同的值（dist_set_node_id）。 */
static uint8_t  g_node_id = (uint8_t)DIST_NODE_LOCAL;

static kv_entry_t   g_kv[DIST_KV_MAX];
static uint32_t     g_kv_n;
static trig_entry_t g_trig[DIST_TASK_MAX];

/* ─────────────────────────── 内部工具 ─────────────────────────── */

static void key_copy(char *dst, const char *src)
{
    size_t i = 0;
    if (src == NULL) { dst[0] = '\0'; return; }
    while (i < DIST_KEY_MAX - 1u && src[i] != '\0') { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int key_eq(const char *a, const char *b)
{
    return strncmp(a, b, DIST_KEY_MAX) == 0;
}

/* V0.8 / D-2（V8-17）：Lamport 时钟持久化。
 * 重启后 g_clock 归 1，而对端 KV 里的 seq 已到几万 → 本机新写入会被 LWW
 * 静默判旧丢弃。持久化到 fnd_config("dist.clock")（kv 注入持久钩子后即可落盘），
 * 首次使用时回载，且只抬不降。 */
static void clock_loaded_ensure(void)
{
#if EOS_SUB_RUNTIME
    if (g_clock_loaded) return;
    uint32_t v = 1u;
    if (fnd_config_get_u32(DIST_CLOCK_KEY, &v, 1u) == FND_OK && v > g_clock)
        g_clock = v;
    if (g_clock == 0u) g_clock = 1u;
    g_clock_loaded = 1;
#endif
}

static void clock_persist(uint32_t v)
{
#if EOS_SUB_RUNTIME
    (void)fnd_config_set_u32(DIST_CLOCK_KEY, v);
#else
    (void)v;
#endif
}

/* 本地写入取时间戳：取当前时钟值，然后推进一格。 */
static uint32_t clock_tick(void)
{
    clock_loaded_ensure();
    osal_crit_key_t k = osal_crit_enter();
    uint32_t s = g_clock++;
    /* 回绕：32 位要 42 亿次写入才会发生（2 秒一次 ≈ 272 年）。
     * 保留这一行不是为了"防回绕"，是为了让"时钟永不返回 0"这条不变量成立 ——
     * 0 在协议里表示"无时间戳"。 */
    if (g_clock == 0u) g_clock = 1u;
    uint32_t next = g_clock;
    osal_crit_exit(k);
    clock_persist(next);
    return s;
}

/* 收到远端时间戳：把本地时钟推到**严格大于**它的位置。 */
static void clock_observe(uint32_t remote)
{
    clock_loaded_ensure();
    osal_crit_key_t k = osal_crit_enter();
    if (remote >= g_clock) g_clock = remote + 1u;
    if (g_clock == 0u) g_clock = 1u;
    uint32_t next = g_clock;
    osal_crit_exit(k);
    clock_persist(next);
}

uint32_t dist_clock(void)
{
    clock_loaded_ensure();
    osal_crit_key_t k = osal_crit_enter();
    uint32_t v = g_clock;
    osal_crit_exit(k);
    return v;
}

void dist_clock_reset_ram(void)
{
    osal_crit_key_t k = osal_crit_enter();
    g_clock = 1u;
#if EOS_SUB_RUNTIME
    g_clock_loaded = 0;
#endif
    osal_crit_exit(k);
}

/* ─────────────────────────── 软总线 ─────────────────────────── */

int dist_set_node_id(uint8_t id)
{
    if (id == 0u || id >= (uint8_t)DIST_NODE_MAX || id == (uint8_t)DIST_BROADCAST)
        return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    g_node_id = id;
    osal_crit_exit(k);
    return FND_OK;
}

uint8_t dist_node_id(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint8_t id = g_node_id;
    osal_crit_exit(k);
    return id;
}

uint8_t dist_peer_id(uint8_t node_id, uint8_t peer_override)
{
    if (peer_override != 0u) return peer_override;
    return (node_id == 1u) ? 2u : 1u;
}

int dist_set_link(dist_link_send_fn fn)
{
    osal_crit_key_t k = osal_crit_enter();
    g_link = fn;
    osal_crit_exit(k);
    return FND_OK;
}

int dist_link_ready(void)
{
    osal_crit_key_t k = osal_crit_enter();
    int ready = (g_link != NULL) ? 1 : 0;
    osal_crit_exit(k);
    return ready;
}

int dist_serialize(const dist_frame_t *f, uint8_t *buf, uint16_t cap)
{
    if (f == NULL || buf == NULL) return FND_E_INVAL;
    if (f->hdr.len > DIST_PAYLOAD_MAX) return FND_E_INVAL;
    if (cap < (uint16_t)(DIST_HDR_SIZE + f->hdr.len)) return FND_E_NOMEM;

    buf[0] = f->hdr.src_node;
    buf[1] = f->hdr.dst_node;
    buf[2] = f->hdr.type;
    buf[3] = f->hdr.flags;
    /* seq 32 位小端（4..7），len 16 位小端（8..9） */
    buf[4] = (uint8_t)(f->hdr.seq & 0xFFu);
    buf[5] = (uint8_t)((f->hdr.seq >> 8) & 0xFFu);
    buf[6] = (uint8_t)((f->hdr.seq >> 16) & 0xFFu);
    buf[7] = (uint8_t)((f->hdr.seq >> 24) & 0xFFu);
    buf[8] = (uint8_t)(f->hdr.len & 0xFFu);
    buf[9] = (uint8_t)((f->hdr.len >> 8) & 0xFFu);

    if (f->hdr.len > 0u)
        memcpy(&buf[DIST_HDR_SIZE], f->payload, f->hdr.len);

    return (int)(DIST_HDR_SIZE + f->hdr.len);
}

int dist_deserialize(const uint8_t *buf, uint16_t len, dist_frame_t *out)
{
    if (buf == NULL || out == NULL) return FND_E_INVAL;
    if (len < DIST_HDR_SIZE) return FND_E_INVAL;

    memset(out, 0, sizeof(*out));
    out->hdr.src_node = buf[0];
    out->hdr.dst_node = buf[1];
    out->hdr.type     = buf[2];
    out->hdr.flags    = buf[3];
    out->hdr.seq      = (uint32_t)buf[4]
                      | ((uint32_t)buf[5] << 8)
                      | ((uint32_t)buf[6] << 16)
                      | ((uint32_t)buf[7] << 24);
    out->hdr.len      = (uint16_t)((uint16_t)buf[8] | ((uint16_t)buf[9] << 8));

    if (out->hdr.len > DIST_PAYLOAD_MAX) return FND_E_INVAL;
    if ((uint16_t)(DIST_HDR_SIZE + out->hdr.len) > len) return FND_E_INVAL;

    if (out->hdr.len > 0u)
        memcpy(out->payload, &buf[DIST_HDR_SIZE], out->hdr.len);

    return FND_OK;
}

/* 内部：用给定时间戳发一帧。
 * 为什么需要它：dist_kv_set 必须让"帧里的时间戳"与"本地表里记的时间戳"是同一个，
 * 否则对端回灌同一条 key 时会用更大的值覆盖本地（值相同，但把时间戳顶上去，
 * 之后本地写入反而被判旧）。 */
static int dist_send_seq(uint8_t dst_node, uint8_t type, const void *payload,
                         uint16_t len, uint32_t seq)
{
    if (len > DIST_PAYLOAD_MAX) return FND_E_INVAL;

    /* 没配节点号就不许发。
     *
     * g_node_id 的默认值 DIST_NODE_LOCAL(0) 是"没配号"的哨兵，而这个 0 会被
     * 对端 `dist_on_frame` 的源地址校验直接拒掉 —— 也就是说"以 src=0 发出去"
     * 等价于"发出去之后再被静默丢弃"。在这里明确失败，故障点就落在发送侧，
     * 而不是让现场去猜"对端为什么不回"。
     *
     * 单机场景走不到这里：没有链路时下面的 fn==NULL 会先返回。 */
    if (g_node_id == (uint8_t)DIST_NODE_LOCAL) return FND_E_STATE;

    osal_crit_key_t k = osal_crit_enter();
    dist_link_send_fn fn = g_link;
    osal_crit_exit(k);

    if (fn == NULL) return FND_E_STATE;    /* 没有链路：明确失败 */

    dist_frame_t f;
    memset(&f, 0, sizeof(f));
    f.hdr.src_node = g_node_id;
    f.hdr.dst_node = dst_node;
    f.hdr.type     = type;
    f.hdr.seq      = seq;
    f.hdr.len      = len;
    if (payload != NULL && len > 0u) memcpy(f.payload, payload, len);

    uint8_t buf[DIST_HDR_SIZE + DIST_PAYLOAD_MAX];
    int n = dist_serialize(&f, buf, (uint16_t)sizeof(buf));
    if (n < 0) return n;
    return fn(buf, (uint16_t)n);
}

/* 公开入口：自动取一个新时间戳 */
int dist_send(uint8_t dst_node, uint8_t type, const void *payload, uint16_t len)
{
    if (len > DIST_PAYLOAD_MAX) return FND_E_INVAL;
    return dist_send_seq(dst_node, type, payload, len, clock_tick());
}

/* 内部：按 LWW 规则更新一条 KV。
 * 比较键是 (seq, node) 的字典序，不是裸 seq —— 两节点在同一时刻写入会得到相同
 * 的时序值，此时必须有一个确定性裁决位，否则两台机器的最终状态取决于收帧顺序。 */
static int kv_apply(const char *key, uint32_t val, uint32_t seq, uint8_t node)
{
    osal_crit_key_t k = osal_crit_enter();

    for (uint32_t i = 0; i < g_kv_n; i++) {
        if (!g_kv[i].used) continue;
        if (!key_eq(g_kv[i].key, key)) continue;

        if (seq > g_kv[i].seq || (seq == g_kv[i].seq && node > g_kv[i].node)) {
            g_kv[i].val  = val;
            g_kv[i].seq  = seq;
            g_kv[i].node = node;
            osal_crit_exit(k);
            return FND_OK;
        }
        osal_crit_exit(k);
        return FND_OK;             /* 本地值更新，丢弃对端的旧值 */
    }

    if (g_kv_n < DIST_KV_MAX) {
        kv_entry_t *e = &g_kv[g_kv_n];
        memset(e, 0, sizeof(*e));
        key_copy(e->key, key);
        e->val  = val;
        e->seq  = seq;
        e->node = node;
        e->used = 1;
        g_kv_n++;
        osal_crit_exit(k);
        return FND_OK;
    }

    /* 表满：明确失败。以前这里静默丢弃并返回 void，调用方以为写成功了。 */
    osal_crit_exit(k);
    return FND_E_NOMEM;
}

int dist_on_frame(const uint8_t *buf, uint16_t len)
{
    dist_frame_t f;
    int rc = dist_deserialize(buf, len, &f);
    if (rc != FND_OK) return rc;

    /* 源地址必须是配过号的合法节点。
     *
     * src=0 是"没调 dist_set_node_id"的固件（默认值就是这个）。放它进来会有两个后果：
     *   ① 本地 KV 会记下 node=0 的时间戳，而 node=0 也是本地默认值 —— 两台都没配号的
     *      机器互相看对方就是"自己"，LWW 的 tie-break 直接失效；
     *   ② 它会推动本地 Lamport 时钟（clock_observe），把本机时间戳抬到一个
     *      来源不明的水平上。
     * 一个没配号的节点本来就不该在总线上发言，丢掉比事后对齐便宜。 */
    if (f.hdr.src_node == 0u || f.hdr.src_node >= (uint8_t)DIST_NODE_MAX)
        return FND_E_INVAL;

    /* 目的地址过滤：不是给本机、也不是广播的帧，直接丢弃。
     *
     * 为什么必须有：链路是一条总线，每个节点都能收到所有人的帧。少了这条，
     * A 发给 C 的 KV_SET 会被 B 也写进自己的表 —— 两节点联调时永远看不出来
     * （只有两个人，dst 总是自己或广播），一上三节点就是数据错乱。
     * 丢在 clock_observe 之前：不是给我的帧不该推动我的逻辑时钟，
     * 否则旁观别人的流量会让本机时间戳虚高，LWW 的因果性被稀释。 */
    if (f.hdr.dst_node != (uint8_t)DIST_BROADCAST &&
        f.hdr.dst_node != g_node_id) {
        return FND_OK;
    }

    /* 任何发给本机的入站帧都先抬本地时钟：这是"此后本地写入一定比它新"的唯一保证。
     * 放在 switch 之前，PING 之类的控制帧也参与。 */
    clock_observe(f.hdr.seq);

    switch (f.hdr.type) {
    case DIST_FRAME_KV_SET: {
        if (f.hdr.len < DIST_KEY_MAX + 4u) return FND_E_INVAL;
        char key[DIST_KEY_MAX];
        memcpy(key, f.payload, DIST_KEY_MAX);
        key[DIST_KEY_MAX - 1u] = '\0';
        uint32_t val = (uint32_t)f.payload[DIST_KEY_MAX]
                     | ((uint32_t)f.payload[DIST_KEY_MAX + 1u] << 8)
                     | ((uint32_t)f.payload[DIST_KEY_MAX + 2u] << 16)
                     | ((uint32_t)f.payload[DIST_KEY_MAX + 3u] << 24);
        return kv_apply(key, val, f.hdr.seq, f.hdr.src_node);
    }
    case DIST_FRAME_TRIGGER: {
        if (f.hdr.len < 2u) return FND_E_INVAL;
        uint16_t task_id = (uint16_t)((uint16_t)f.payload[0] | ((uint16_t)f.payload[1] << 8));
        dist_trigger_fn fn = NULL;
        osal_crit_key_t k = osal_crit_enter();
        for (uint32_t i = 0; i < DIST_TASK_MAX; i++) {
            if (g_trig[i].used && g_trig[i].id == task_id) { fn = g_trig[i].fn; break; }
        }
        osal_crit_exit(k);
        if (fn == NULL) return FND_E_NODEV;
        fn(f.hdr.src_node, &f.payload[2], (uint16_t)(f.hdr.len - 2u));
        return FND_OK;
    }
    default:
        /* 未知类型：静默丢弃。协议里没有"必须回应未知帧"的约定，
         * 也不该为它报错 —— 对端版本更新时这里会先收到新类型。 */
        return FND_OK;
    }
}

/* ─────────────────────────── 服务注册 ─────────────────────────── */

/* 接口表：把三个能力收成一个 ops 结构，供 samgr_get 返回 */
typedef struct {
    int (*kv_set)(const char *key, uint32_t value);
    int (*kv_get)(const char *key, uint32_t *out);
    int (*kv_sync)(uint8_t dst_node);
    int (*trigger)(uint8_t dst_node, uint16_t task_id, const void *arg, uint16_t len);
} dist_ops_t;

static const dist_ops_t g_dist_ops = {
    dist_kv_set,
    dist_kv_get,
    dist_kv_sync,
    dist_sched_trigger,
};

int dist_register(void)
{
    samgr_sa_desc_t d;
    memset(&d, 0, sizeof(d));
    d.id         = SA_ID_DIST;
    d.name       = "dist";
    d.iface_type = "dist_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_READY;
    /* AUTO 而不是"注册即就绪"：让 READY 阶段的 run_stage 真的有事可做。
     * 本服务没有独立的启动动作（ops 无 on_start），start_with_deps 对这类服务
     * 直接置 READY，所以语义上没有变化 —— 变的是"谁负责把它拉起来"：
     * 以前是注册者自己，现在是编排。 */
    d.flags      = SA_F_AUTO;
    d.iface      = &g_dist_ops;
    d.caps       = 0x01u;              /* 能力位：支持分布式 */
    return samgr_register(&d);
}

/* ─────────────────────────── KV 同步 ─────────────────────────── */

int dist_kv_set(const char *key, uint32_t value)
{
    if (key == NULL || key[0] == '\0') return FND_E_INVAL;

    uint32_t seq = clock_tick();
    int rc = kv_apply(key, value, seq, g_node_id);
    if (rc != FND_OK) return rc;          /* 表满：明确失败，不谎报成功 */

    /* 有链路才广播；没有链路不算失败 —— 本地写入本身是成功的。
     * 帧里用同一个 seq：对端回灌同一条 key 时才不会把时间戳顶到本地之上。 */
    if (dist_link_ready()) {
        uint8_t buf[DIST_KEY_MAX + 4u];
        memset(buf, 0, sizeof(buf));
        key_copy((char *)buf, key);
        buf[DIST_KEY_MAX]      = (uint8_t)(value & 0xFFu);
        buf[DIST_KEY_MAX + 1u] = (uint8_t)((value >> 8) & 0xFFu);
        buf[DIST_KEY_MAX + 2u] = (uint8_t)((value >> 16) & 0xFFu);
        buf[DIST_KEY_MAX + 3u] = (uint8_t)((value >> 24) & 0xFFu);
        (void)dist_send_seq((uint8_t)DIST_BROADCAST, DIST_FRAME_KV_SET,
                            buf, (uint16_t)sizeof(buf), seq);
    }
    return FND_OK;
}

int dist_kv_get(const char *key, uint32_t *out)
{
    if (key == NULL || out == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    int rc = FND_E_NODEV;
    for (uint32_t i = 0; i < g_kv_n; i++) {
        if (!g_kv[i].used) continue;
        if (!key_eq(g_kv[i].key, key)) continue;
        *out = g_kv[i].val;
        rc = FND_OK;
        break;
    }
    osal_crit_exit(k);
    return rc;
}

int dist_kv_sync(uint8_t dst_node)
{
    if (!dist_link_ready()) return FND_E_STATE;

    /* 逐条取、逐条发，不在栈上做整表快照。
     * 以前是 kv_entry_t snap[64]（1.5 KB）—— MCU 上一条任务栈才 1~2 KB，
     * 一次 sync 就把栈打穿。现在每条只占 24 B。 */
    uint32_t n;
    osal_crit_key_t k0 = osal_crit_enter();
    n = (g_kv_n > DIST_KV_MAX) ? DIST_KV_MAX : g_kv_n;
    osal_crit_exit(k0);

    int worst = FND_OK;
    for (uint32_t i = 0; i < n; i++) {
        kv_entry_t e;
        int have = 0;

        osal_crit_key_t k = osal_crit_enter();
        if (g_kv[i].used) { e = g_kv[i]; have = 1; }
        osal_crit_exit(k);
        if (!have) continue;

        uint8_t buf[DIST_KEY_MAX + 4u];
        memset(buf, 0, sizeof(buf));
        memcpy(buf, e.key, DIST_KEY_MAX);
        buf[DIST_KEY_MAX]      = (uint8_t)(e.val & 0xFFu);
        buf[DIST_KEY_MAX + 1u] = (uint8_t)((e.val >> 8) & 0xFFu);
        buf[DIST_KEY_MAX + 2u] = (uint8_t)((e.val >> 16) & 0xFFu);
        buf[DIST_KEY_MAX + 3u] = (uint8_t)((e.val >> 24) & 0xFFu);

        /* 用条目自己的时间戳发：对端按 LWW 比较时，判据必须与本机一致 */
        int rc = dist_send_seq(dst_node, DIST_FRAME_KV_SET,
                               buf, (uint16_t)sizeof(buf), e.seq);
        if (rc != FND_OK && worst == FND_OK) worst = rc;
    }
    return worst;
}

uint32_t dist_kv_count(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_kv_n;
    osal_crit_exit(k);
    return n;
}

/* ─────────────────────────── 跨节点触发 ─────────────────────────── */

int dist_sched_register(uint16_t task_id, dist_trigger_fn fn)
{
    if (task_id == 0u || fn == NULL) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < DIST_TASK_MAX; i++) {
        if (g_trig[i].used && g_trig[i].id == task_id) {
            osal_crit_exit(k);
            return FND_E_STATE;      /* 重复注册 */
        }
    }
    for (uint32_t i = 0; i < DIST_TASK_MAX; i++) {
        if (!g_trig[i].used) {
            g_trig[i].id   = task_id;
            g_trig[i].fn   = fn;
            g_trig[i].used = 1;
            osal_crit_exit(k);
            return FND_OK;
        }
    }
    osal_crit_exit(k);
    return FND_E_NOMEM;
}

int dist_sched_trigger(uint8_t dst_node, uint16_t task_id,
                       const void *arg, uint16_t len)
{
    if (task_id == 0u) return FND_E_INVAL;
    if (len > (uint16_t)(DIST_PAYLOAD_MAX - 2u)) return FND_E_INVAL;

    uint8_t buf[DIST_PAYLOAD_MAX];
    buf[0] = (uint8_t)(task_id & 0xFFu);
    buf[1] = (uint8_t)(task_id >> 8);
    if (arg != NULL && len > 0u) memcpy(&buf[2], arg, len);

    return dist_send(dst_node, DIST_FRAME_TRIGGER, buf, (uint16_t)(2u + len));
}
