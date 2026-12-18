/*
 * hdf_mock.c —— 统一 mock 层（V0.2 新增，R3/R5 的应对）
 *
 * 要解决的问题：
 *   6 类外设 × 2 后端 = 12 套用例。如果每类外设各写一套"假器件"，
 *   用例会长出 6 种不同的断言风格，且 mock 与真实驱动行为必然漂移（R5）。
 *
 * 做法：
 *   - 一个统一的"事务入口" dispatch，所有 host LL 都从这里取应答
 *   - 一个统一的"事务记录"，断言时序与字节流不依赖各驱动的私有计数器
 *   - 一个统一的失败注入，断言重试次数与错误映射
 *
 * 刻意不做的事：
 *   不模拟电气时序，不模拟时钟拉伸，不模拟仲裁丢失的波形。
 *   mock 能证明"协议字节流与状态机对不对"，不能证明"波形对不对"——
 *   后者只能上板（V0.3）。交付报告必须写清这条边界。
 */

#include <string.h>

#include "hdf_internal.h"

#define MOCK_MODEL_MAX 4
#define MOCK_LOG_MAX   HDF_MOCK_LOG_MAX

typedef struct {
    uint16_t           addr;      /* 0xFFFF = 通配 */
    hdf_mock_handler_t fn;
    void              *ctx;
    uint8_t            used;
} mock_model_t;

typedef struct {
    mock_model_t  model[MOCK_MODEL_MAX];
    hdf_mock_rec_t log[MOCK_LOG_MAX];
    uint32_t       log_head;      /* 下一个写入位置 */
    uint32_t       log_cnt;       /* 累计（用于断言"发生了 N 次"） */
    uint32_t       xfers;
    int            fail_left;
    int            fail_err;
} mock_kind_t;

static mock_kind_t g_mock[HDF_MOCK_KIND_N];

static int kind_ok(int kind)
{
    return kind >= 0 && kind < HDF_MOCK_KIND_N;
}

void hdf_mock_reset(void)
{
    memset(g_mock, 0, sizeof(g_mock));
}

int hdf_mock_attach(int kind, uint16_t addr, hdf_mock_handler_t fn, void *ctx)
{
    if (!kind_ok(kind) || fn == NULL) return HDF_E_INVAL;

    for (uint32_t i = 0; i < MOCK_MODEL_MAX; i++) {
        if (g_mock[kind].model[i].used) continue;
        g_mock[kind].model[i].used = 1;
        g_mock[kind].model[i].addr = addr;
        g_mock[kind].model[i].fn   = fn;
        g_mock[kind].model[i].ctx  = ctx;
        return HDF_OK;
    }
    return HDF_E_NOMEM;
}

int hdf_mock_detach(int kind, uint16_t addr)
{
    if (!kind_ok(kind)) return HDF_E_INVAL;
    for (uint32_t i = 0; i < MOCK_MODEL_MAX; i++) {
        if (g_mock[kind].model[i].used && g_mock[kind].model[i].addr == addr) {
            memset(&g_mock[kind].model[i], 0, sizeof(mock_model_t));
            return HDF_OK;
        }
    }
    return HDF_E_NODEV;
}

void hdf_mock_fail_next(int kind, int n, int err)
{
    if (!kind_ok(kind)) return;
    g_mock[kind].fail_left = n;
    g_mock[kind].fail_err  = (err == 0) ? HDF_E_IO : err;
}

uint32_t hdf_mock_xfers(int kind)
{
    return kind_ok(kind) ? g_mock[kind].xfers : 0u;
}

uint32_t hdf_mock_log_count(int kind)
{
    return kind_ok(kind) ? g_mock[kind].log_cnt : 0u;
}

const hdf_mock_rec_t *hdf_mock_log_at(int kind, uint32_t idx)
{
    if (!kind_ok(kind) || g_mock[kind].log_cnt == 0) return NULL;

    /* idx 是"从最早保留的那条开始"的序号，便于按顺序断言 */
    uint32_t avail = (g_mock[kind].log_cnt < MOCK_LOG_MAX) ? g_mock[kind].log_cnt : MOCK_LOG_MAX;
    if (idx >= avail) return NULL;

    uint32_t oldest = (g_mock[kind].log_cnt <= MOCK_LOG_MAX)
                    ? 0u : g_mock[kind].log_head;
    return &g_mock[kind].log[(oldest + idx) % MOCK_LOG_MAX];
}

static void log_push(int kind, uint16_t addr, int rc,
                     const uint8_t *tx, size_t txlen,
                     const uint8_t *rx, size_t rxlen)
{
    hdf_mock_rec_t *r = &g_mock[kind].log[g_mock[kind].log_head];
    memset(r, 0, sizeof(*r));
    r->kind  = kind;
    r->addr  = addr;
    r->rc    = rc;
    r->txlen = (uint16_t)((txlen > sizeof(r->tx)) ? sizeof(r->tx) : txlen);
    r->rxlen = (uint16_t)((rxlen > sizeof(r->rx)) ? sizeof(r->rx) : rxlen);
    if (tx != NULL && r->txlen > 0) memcpy(r->tx, tx, r->txlen);
    if (rx != NULL && r->rxlen > 0) memcpy(r->rx, rx, r->rxlen);

    g_mock[kind].log_head = (g_mock[kind].log_head + 1u) % MOCK_LOG_MAX;
    g_mock[kind].log_cnt++;
}

int hdf_mock_dispatch(int kind, uint16_t addr,
                      const uint8_t *tx, size_t txlen,
                      uint8_t *rx, size_t rxlen)
{
    if (!kind_ok(kind)) return HDF_E_INVAL;

    g_mock[kind].xfers++;

    /* 1. 注入失败优先：让"重试与错误映射"可以被确定性复现 */
    if (g_mock[kind].fail_left > 0) {
        g_mock[kind].fail_left--;
        int err = g_mock[kind].fail_err;
        log_push(kind, addr, err, tx, txlen, NULL, 0);
        return err;
    }

    /* 2. 找器件模型：精确地址优先，其次通配 */
    mock_model_t *hit = NULL;
    for (uint32_t i = 0; i < MOCK_MODEL_MAX; i++) {
        mock_model_t *m = &g_mock[kind].model[i];
        if (!m->used) continue;
        if (m->addr == addr) { hit = m; break; }
        if (m->addr == 0xFFFFu && hit == NULL) hit = m;
    }

    /* 3. 没有模型：交给调用方决定"总线空"的语义（I2C=NACK，SPI=0xFF） */
    if (hit == NULL) {
        log_push(kind, addr, HDF_E_NODEV, tx, txlen, NULL, 0);
        return HDF_E_NODEV;
    }

    int rc = hit->fn(kind, addr, tx, txlen, rx, rxlen, hit->ctx);
    log_push(kind, addr, rc, tx, txlen, rx, rxlen);
    return rc;
}
