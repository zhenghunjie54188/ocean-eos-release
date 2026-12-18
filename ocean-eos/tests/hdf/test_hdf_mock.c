/*
 * test_hdf_mock.c —— 统一 mock 层自检（V0.2 / W1）
 *
 * 为什么 mock 层本身要有用例：
 *   它现在是 6 类外设用例的共同地基。地基如果有偏差（记录顺序错、失败注入
 *   数错一格），会以"外设用例莫名其妙红一条"的形式暴露，排查成本极高。
 *   所以先证明地基自己的语义。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hdf_internal.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }

static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

/* 一个最小模型：把 tx 的每个字节 +1 写回 rx */
static int echo_plus1(int kind, uint16_t addr, const uint8_t *tx, size_t txlen,
                      uint8_t *rx, size_t rxlen, void *ctx)
{
    (void)kind; (void)addr;
    int *calls = (int *)ctx;
    if (calls != NULL) (*calls)++;
    if (tx == NULL || rx == NULL) return HDF_E_INVAL;

    size_t n = (txlen < rxlen) ? txlen : rxlen;
    for (size_t i = 0; i < n; i++) rx[i] = (uint8_t)(tx[i] + 1u);
    return HDF_OK;
}

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_attach_and_dispatch(void)
{
    t_begin("T1 挂模型后按地址命中");

    hdf_mock_reset();
    int calls = 0;
    CHECK(hdf_mock_attach(HDF_MOCK_I2C, 0x44u, echo_plus1, &calls) == HDF_OK, "挂模型失败");

    uint8_t tx[2] = { 0x10, 0x20 };
    uint8_t rx[2] = { 0 };
    CHECK(hdf_mock_dispatch(HDF_MOCK_I2C, 0x44u, tx, 2, rx, 2) == HDF_OK, "派发失败");
    CHECK(rx[0] == 0x11 && rx[1] == 0x21, "应答不对：%02X %02X", rx[0], rx[1]);
    CHECK(calls == 1, "模型被调用 %d 次", calls);

    /* 未注册的地址 → 无器件 */
    CHECK(hdf_mock_dispatch(HDF_MOCK_I2C, 0x45u, tx, 2, rx, 2) == HDF_E_NODEV,
          "未注册地址竟返回成功");

    t_pass();
}

static void test_log(void)
{
    t_begin("T2 事务记录：顺序与内容");

    hdf_mock_reset();
    (void)hdf_mock_attach(HDF_MOCK_I2C, 0x44u, echo_plus1, NULL);

    uint8_t tx1[1] = { 0x01 }, rx1[1] = { 0 };
    uint8_t tx2[1] = { 0x02 }, rx2[1] = { 0 };
    (void)hdf_mock_dispatch(HDF_MOCK_I2C, 0x44u, tx1, 1, rx1, 1);
    (void)hdf_mock_dispatch(HDF_MOCK_I2C, 0x44u, tx2, 1, rx2, 1);

    CHECK(hdf_mock_log_count(HDF_MOCK_I2C) == 2u, "记录条数应为 2，实为 %u",
          (unsigned)hdf_mock_log_count(HDF_MOCK_I2C));

    const hdf_mock_rec_t *r0 = hdf_mock_log_at(HDF_MOCK_I2C, 0);
    const hdf_mock_rec_t *r1 = hdf_mock_log_at(HDF_MOCK_I2C, 1);
    CHECK(r0 != NULL && r1 != NULL, "取记录失败");
    CHECK(r0->tx[0] == 0x01 && r0->rx[0] == 0x02, "第 1 条记录内容不对");
    CHECK(r1->tx[0] == 0x02 && r1->rx[0] == 0x03, "第 2 条记录内容不对");
    CHECK(hdf_mock_log_at(HDF_MOCK_I2C, 2) == NULL, "越界取记录未返回 NULL");

    t_pass();
}

static void test_fail_next(void)
{
    t_begin("T3 失败注入：次数精确");

    hdf_mock_reset();
    int calls = 0;
    (void)hdf_mock_attach(HDF_MOCK_UART, 0xFFFFu, echo_plus1, &calls);

    hdf_mock_fail_next(HDF_MOCK_UART, 2, HDF_E_TIMEOUT);

    uint8_t tx[1] = { 0x00 }, rx[1] = { 0 };
    CHECK(hdf_mock_dispatch(HDF_MOCK_UART, 0u, tx, 1, rx, 1) == HDF_E_TIMEOUT, "第 1 次未注入");
    CHECK(hdf_mock_dispatch(HDF_MOCK_UART, 0u, tx, 1, rx, 1) == HDF_E_TIMEOUT, "第 2 次未注入");
    CHECK(hdf_mock_dispatch(HDF_MOCK_UART, 0u, tx, 1, rx, 1) == HDF_OK, "第 3 次不该再失败");
    CHECK(calls == 1, "注入期间不该调用模型（实际调用 %d 次）", calls);

    t_pass();
}

static void test_detach(void)
{
    t_begin("T4 摘除模型后回到无器件");

    hdf_mock_reset();
    (void)hdf_mock_attach(HDF_MOCK_SPI, 0u, echo_plus1, NULL);
    CHECK(hdf_mock_detach(HDF_MOCK_SPI, 0u) == HDF_OK, "摘除失败");
    CHECK(hdf_mock_detach(HDF_MOCK_SPI, 0u) == HDF_E_NODEV, "重复摘除未报错");

    uint8_t tx[1] = { 0 }, rx[1] = { 0 };
    CHECK(hdf_mock_dispatch(HDF_MOCK_SPI, 0u, tx, 1, rx, 1) == HDF_E_NODEV, "摘除后仍能派发");

    t_pass();
}

static void test_table_full(void)
{
    t_begin("T5 模型表满返回 NOMEM");

    hdf_mock_reset();
    for (int i = 0; i < 4; i++)
        CHECK(hdf_mock_attach(HDF_MOCK_ADC, (uint16_t)i, echo_plus1, NULL) == HDF_OK,
              "第 %d 个模型挂载失败", i);

    CHECK(hdf_mock_attach(HDF_MOCK_ADC, 9u, echo_plus1, NULL) == HDF_E_NOMEM,
          "表满未返回 NOMEM");

    t_pass();
}

static void test_wildcard(void)
{
    t_begin("T6 通配地址 0xFFFF");

    hdf_mock_reset();
    (void)hdf_mock_attach(HDF_MOCK_UART, 0xFFFFu, echo_plus1, NULL);

    uint8_t tx[1] = { 0x41 }, rx[1] = { 0 };
    CHECK(hdf_mock_dispatch(HDF_MOCK_UART, 0x1234u, tx, 1, rx, 1) == HDF_OK, "通配未命中");
    CHECK(rx[0] == 0x42, "通配应答不对：%02X", rx[0]);

    t_pass();
}

int main(void)
{
    printf("=== 统一 mock 层自检 ===\n\n");

    test_attach_and_dispatch();
    test_log();
    test_fail_next();
    test_detach();
    test_table_full();
    test_wildcard();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
