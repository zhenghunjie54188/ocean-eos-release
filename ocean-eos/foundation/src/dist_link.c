/*
 * dist_link.c —— 帧流层实现（SOF / 长度 / CRC8 分帧）
 *
 * 接收是一个五态状态机，逐字节推进。为什么不用"先攒够 4 字节再解析"那种写法：
 *   那样每次都要判断"缓冲区里还剩几个字节是不是够一个头"，分支比状态机多，
 *   而且半个头留在缓冲里时的续接逻辑更容易写错。状态机每字节一次 switch，
 *   MCU 上一次几十个周期，代价可以忽略。
 *
 * CRC8 用多项式 0x07（CRC-8/SMBUS 同款）。选它是因为查表只要 256 B 也可以
 * 不查表直接算（8 次移位/字节）—— 在 115200 波特率下每字节约 1.7 万周期预算，
 * 逐位算完全够，省掉 256 B 的表更划算。
 *
 * 校验范围是「长度两字节 + 载荷」，不含 SOF（见 crc8_frame 的说明）。
 */

#include <string.h>

#include "dist_link.h"
#include "kal.h"

/* ─────────────────────────── 状态机 ─────────────────────────── */

typedef enum {
    LS_WAIT_SOF = 0,
    LS_LEN_LO,
    LS_LEN_HI,
    LS_PAYLOAD,
    LS_CRC
} link_state_t;

static struct {
    link_state_t state;
    uint16_t     len;      /* 声明的 payload 长度 */
    uint16_t     got;      /* 已收 payload 字节数 */
    uint8_t      payload[DIST_LINK_PAYLOAD_MAX];
    uint32_t     rx_frames;
    uint32_t     rx_dropped;
    uint32_t     tx_frames;
    uint32_t     last_rx_ms;        /* 最后一次成功收帧的毫秒时刻（0 = 还没收过） */
    uint32_t     partial_ms;        /* 进入半帧状态的时刻（0 = 当前不在半帧状态） */
    uint32_t     partial_timeouts;  /* 半帧超时强制复位的次数 */
} g_link;

/* tick 用来判断"这期间有没有新帧"的快照。放在结构体外，
 * 因为它是 tick 的私有状态，不该被 dist_link_reset 之外的人看到。 */
static uint32_t g_seen_frames;

static dist_link_out_fn g_out;

/* ─────────────────────────── CRC8 ─────────────────────────── */

/* CRC 需要"分两段算"（长度头 + 载荷），所以拆成可续算的形式：
 * 先喂 2 字节长度，再把返回值当初值喂载荷。 */
static uint8_t crc8_update(uint8_t crc, const uint8_t *p, uint16_t n)
{
    for (uint16_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (uint8_t b = 0; b < 8u; b++)
            crc = (uint8_t)((crc & 0x80u) ? ((uint8_t)(crc << 1) ^ 0x07u)
                                          : (uint8_t)(crc << 1));
    }
    return crc;
}

/* 帧校验范围：**长度两字节 + 载荷**。
 *
 * 为什么不只校验载荷：长度字节掉一位时（0x10 → 0x00），接收方会按新长度截断
 * 或拉长载荷，只要那一段凑巧 CRC 对上就当成合法帧收下 —— 概率 1/256，
 * 而串口上"偶尔掉一位"正是最常见的故障。把长度也纳入校验，同一个错就变成
 * 必被拒（1/65536 量级），代价是发送端多算 2 字节。
 *
 * 注意这是**线格式不变、校验范围变**的改动：老固件算出的 CRC 与新的不一致，
 * 两端必须一起升级。仓库内两端同源，可以这么改；对外发布后才需要版本协商。 */
static uint8_t crc8_frame(uint16_t len, const uint8_t *payload)
{
    const uint8_t hdr[2] = { (uint8_t)(len & 0xFFu), (uint8_t)(len >> 8) };
    return crc8_update(crc8_update(0x00u, hdr, 2u), payload, len);
}

/* ─────────────────────────── 配置 ─────────────────────────── */

void dist_link_set_out(dist_link_out_fn fn)
{
    osal_crit_key_t k = osal_crit_enter();
    g_out = fn;
    osal_crit_exit(k);
}

int dist_link_out_ready(void)
{
    osal_crit_key_t k = osal_crit_enter();
    int ready = (g_out != NULL) ? 1 : 0;
    osal_crit_exit(k);
    return ready;
}

/* ─────────────────────────── 发送 ─────────────────────────── */

int dist_link_pack(const uint8_t *payload, uint16_t len, uint8_t *buf, uint16_t cap)
{
    if (payload == NULL || buf == NULL) return FND_E_INVAL;
    if (len > DIST_LINK_PAYLOAD_MAX) return FND_E_INVAL;
    if (cap < (uint16_t)(len + DIST_LINK_OVERHEAD)) return FND_E_NOMEM;

    buf[0] = DIST_LINK_SOF;
    buf[1] = (uint8_t)(len & 0xFFu);
    buf[2] = (uint8_t)(len >> 8);
    if (len > 0u) memcpy(&buf[3], payload, len);
    buf[3u + len] = crc8_frame(len, payload);
    return (int)(len + DIST_LINK_OVERHEAD);
}

int dist_link_send(const uint8_t *buf, uint16_t len)
{
    if (buf == NULL) return FND_E_INVAL;
    if (len > DIST_LINK_PAYLOAD_MAX) return FND_E_INVAL;

    osal_crit_key_t k = osal_crit_enter();
    dist_link_out_fn fn = g_out;
    osal_crit_exit(k);

    if (fn == NULL) return FND_E_STATE;      /* 没有出口：明确失败 */

    uint8_t wire[DIST_LINK_FRAME_MAX];
    int n = dist_link_pack(buf, len, wire, (uint16_t)sizeof(wire));
    if (n < 0) return n;

    int rc = fn(wire, (uint16_t)n);
    if (rc == FND_OK) {
        k = osal_crit_enter();
        g_link.tx_frames++;
        osal_crit_exit(k);
    }
    return rc;
}

/* ─────────────────────────── 接收 ─────────────────────────── */

static void drop_and_resync(void)
{
    g_link.rx_dropped++;
    g_link.state = LS_WAIT_SOF;
    g_link.len   = 0u;
    g_link.got   = 0u;
}

uint16_t dist_link_feed(const uint8_t *buf, uint16_t len)
{
    if (buf == NULL || len == 0u) return 0u;

    uint16_t done = 0u;

    for (uint16_t i = 0; i < len; i++) {
        uint8_t c = buf[i];

        switch (g_link.state) {
        case LS_WAIT_SOF:
            /* 非 SOF 的字节直接丢：那多半是上一帧的尾巴或线路噪声。
             * 这里**不计入 drop**，否则噪声会让统计看起来像"协议在频繁出错"。 */
            if (c == DIST_LINK_SOF) g_link.state = LS_LEN_LO;
            break;

        case LS_LEN_LO:
            g_link.len = c;
            g_link.state = LS_LEN_HI;
            break;

        case LS_LEN_HI:
            g_link.len = (uint16_t)(g_link.len | ((uint16_t)c << 8));
            g_link.got = 0u;
            if (g_link.len > DIST_LINK_PAYLOAD_MAX) {
                /* 长度非法：多半是误同步到载荷里的 0x7E。回 WAIT_SOF 重新找头。 */
                drop_and_resync();
            } else {
                g_link.state = (g_link.len == 0u) ? LS_CRC : LS_PAYLOAD;
            }
            break;

        case LS_PAYLOAD:
            g_link.payload[g_link.got++] = c;
            if (g_link.got >= g_link.len) g_link.state = LS_CRC;
            break;

        case LS_CRC: {
            uint8_t want = crc8_frame(g_link.len, g_link.payload);
            if (c == want) {
                g_link.rx_frames++;
                /* 先复位状态再回调：回调里可能（通过回环链路）再次进来喂字节，
                 * 状态不复位会被当成同一帧的续传。 */
                uint16_t n = g_link.len;
                g_link.state = LS_WAIT_SOF;
                g_link.len = 0u;
                g_link.got = 0u;
                (void)dist_on_frame(g_link.payload, n);
                done++;
            } else {
                drop_and_resync();
            }
            break;
        }

        default:
            drop_and_resync();
            break;
        }
    }

    return done;
}

/* ─────────────────────────── 诊断 ─────────────────────────── */

uint32_t dist_link_rx_frames(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_link.rx_frames;
    osal_crit_exit(k);
    return n;
}

uint32_t dist_link_rx_dropped(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_link.rx_dropped;
    osal_crit_exit(k);
    return n;
}

uint32_t dist_link_tx_frames(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_link.tx_frames;
    osal_crit_exit(k);
    return n;
}

void dist_link_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    memset(&g_link, 0, sizeof(g_link));
    g_link.state = LS_WAIT_SOF;
    g_seen_frames = 0u;
    osal_crit_exit(k);
}

/* ─────────────────────────── 超时维护 ─────────────────────────── */

void dist_link_tick(uint32_t now_ms)
{
    /* 0 当哨兵，而启动瞬间 now_ms 完全可能是 0 —— 挪开一位，避免
     * "刚进入半帧状态" 与 "不在半帧状态" 在第一个 tick 里混淆。 */
    if (now_ms == 0u) now_ms = 1u;

    osal_crit_key_t k = osal_crit_enter();

    /* ① 收帧计数有变化 → 刷新"最后收帧时刻"。
     *    用计数变化而不是在 feed 里取时间：feed 可能被 ISR 调用，
     *    在里面调 osal_time 会把时间源的约束扩散到中断上下文。 */
    if (g_link.rx_frames != g_seen_frames) {
        g_seen_frames = g_link.rx_frames;
        g_link.last_rx_ms = now_ms;
    }

    /* ② 半帧超时 */
    if (g_link.state != LS_WAIT_SOF) {
        if (g_link.partial_ms == 0u) {
            g_link.partial_ms = now_ms;
        } else if ((uint32_t)(now_ms - g_link.partial_ms) > DIST_LINK_PARTIAL_TIMEOUT_MS) {
            g_link.partial_timeouts++;
            g_link.rx_dropped++;        /* 半帧丢弃同样是丢了一帧 */
            g_link.state = LS_WAIT_SOF;
            g_link.len   = 0u;
            g_link.got   = 0u;
            g_link.partial_ms = 0u;
        }
    } else {
        g_link.partial_ms = 0u;
    }

    osal_crit_exit(k);
}

int dist_link_up(uint32_t now_ms)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t last = g_link.last_rx_ms;
    osal_crit_exit(k);

    if (last == 0u) return 0;       /* 从来没收到过：不能假装链路是通的 */
    if (now_ms == 0u) now_ms = 1u;
    return ((uint32_t)(now_ms - last) <= DIST_LINK_RX_TIMEOUT_MS) ? 1 : 0;
}

uint32_t dist_link_partial_timeouts(void)
{
    osal_crit_key_t k = osal_crit_enter();
    uint32_t n = g_link.partial_timeouts;
    osal_crit_exit(k);
    return n;
}
