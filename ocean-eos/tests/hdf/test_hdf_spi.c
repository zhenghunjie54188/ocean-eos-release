/*
 * test_hdf_spi.c —— SPI 控制器验证（V0.2 / W1）
 *
 * 后端 A（真实后端）：host_spi_ll + CS 电平记录，断言"全双工字节流"。
 * 后端 B（mock 器件）：hdf_mock_attach 挂一个假 NOR Flash，按 JEDEC 命令应答。
 *
 * 为什么用一个"器件模型"而不是再写一套 SPI 断言：
 *   器件模型是"同一套用例能跑两种后端"的载体（R3）。
 *   以后接真 Flash 驱动时，把模型换成真芯片，用例本身不用改。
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

/* ─────────────────────────── 准备 ─────────────────────────── */

#define SPI_CS_PIN 5u

static const hdf_spi_cfg_t g_cfg = {
    .speed_hz = 1000000u, .mode = 0u, .cs_pin = SPI_CS_PIN,
};

static const hdf_device_desc_t g_desc = {
    .path = "/dev/spi0", .driver = "spi_bus", .role = "spi.main",
    .init_level = HDF_INIT_CONTROLLER, .config = &g_cfg,
};

static int prepare(void)
{
    hdf_registry_reset();
    hdf_bus_reset();
    hdf_host_spi_reset();
    hdf_mock_reset();
    (void)hdf_bring_host_spi();

    int rc = hdf_driver_register(&hdf_driver_spi_bus);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc)) != HDF_OK) return rc;
    return hdf_init();
}

static const spi_ops_t *spi_ops(void)
{
    hdf_device_t dev = hdf_device_get_role("spi.main");
    if (dev == NULL) return NULL;
    const spi_ops_t *s = HDF_SERVICE_GET(dev, HDF_IFACE_SPI, 1, 1, spi_ops_t);
    (void)hdf_device_put(dev);
    return s;
}

/* 假 NOR Flash：只实现 JEDEC ID（0x9F）与读状态（0x05） */
static int fake_nor(int kind, uint16_t addr, const uint8_t *tx, size_t txlen,
                    uint8_t *rx, size_t rxlen, void *ctx)
{
    (void)kind; (void)addr; (void)ctx;
    if (tx == NULL || txlen == 0 || rx == NULL || rxlen == 0) return HDF_E_INVAL;

    for (size_t i = 0; i < rxlen; i++) {
        switch (tx[0]) {
        case 0x9Fu:                            /* JEDEC ID：EF 40 18 */
            rx[i] = (i == 0) ? 0xEFu : (i == 1) ? 0x40u : 0x18u;
            break;
        case 0x05u:                            /* 状态寄存器：空闲 */
            rx[i] = 0x00u;
            break;
        default:
            rx[i] = 0xFFu;
            break;
        }
    }
    return HDF_OK;
}

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_bringup(void)
{
    t_begin("T1 上电与能力位");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t dev = hdf_device_get_role("spi.main");
    CHECK(dev != NULL, "角色未找到");
    CHECK(strcmp(dev->service_type, HDF_IFACE_SPI) == 0, "服务类型应为 spi");
    CHECK(hdf_device_caps(dev) & HDF_SPI_CAP_CS_SW, "未声明软件 CS 能力");
    CHECK(hdf_host_spi_speed() == 1000000u, "时钟未下发（%u）", (unsigned)hdf_host_spi_speed());
    CHECK(hdf_host_spi_mode() == 0u, "模式未下发");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_transfer_no_device(void)
{
    t_begin("T2 总线无器件：MISO 读回 0xFF");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const spi_ops_t *s = spi_ops();
    hdf_device_t dev = hdf_device_get_role("spi.main");
    CHECK(s != NULL && dev != NULL, "取设备/ops 失败");

    uint8_t tx[4] = { 0x9F, 0, 0, 0 };
    uint8_t rx[4] = { 0 };
    CHECK(s->transfer(dev, tx, rx, sizeof(tx), 10000u) == HDF_OK, "传输失败");
    for (size_t i = 0; i < sizeof(rx); i++)
        CHECK(rx[i] == 0xFFu, "第 %u 字节应为 0xFF，实为 0x%02X", (unsigned)i, rx[i]);
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_transfer_with_model(void)
{
    t_begin("T3 器件模型：读 JEDEC ID");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    CHECK(hdf_mock_attach(HDF_MOCK_SPI, 0u, fake_nor, NULL) == HDF_OK, "挂模型失败");

    const spi_ops_t *s = spi_ops();
    hdf_device_t dev = hdf_device_get_role("spi.main");
    CHECK(s != NULL && dev != NULL, "取设备/ops 失败");

    uint8_t tx[4] = { 0x9F, 0, 0, 0 };
    uint8_t rx[4] = { 0 };
    CHECK(s->transfer(dev, tx, rx, sizeof(tx), 10000u) == HDF_OK, "传输失败");
    CHECK(rx[0] == 0xEFu && rx[1] == 0x40u && rx[2] == 0x18u,
          "JEDEC ID 不对：%02X %02X %02X", rx[0], rx[1], rx[2]);

    /* 事务记录应当留下这一笔（统一 mock 的价值：断言不依赖驱动私有计数器） */
    CHECK(hdf_mock_log_count(HDF_MOCK_SPI) == 1u, "事务记录条数不对");
    const hdf_mock_rec_t *r = hdf_mock_log_at(HDF_MOCK_SPI, 0);
    CHECK(r != NULL && r->tx[0] == 0x9Fu, "记录里的命令字节不对");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_cs_sequence(void)
{
    t_begin("T4 CS 与传输顺序（S2）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const spi_ops_t *s = spi_ops();
    hdf_device_t dev = hdf_device_get_role("spi.main");
    CHECK(s != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(s->cs(dev, 0) == HDF_OK, "拉低 CS 失败");
    CHECK(hdf_host_spi_last_cs() == 0, "CS 未拉低");

    uint8_t tx[2] = { 0x05, 0x00 };
    uint8_t rx[2] = { 0 };
    CHECK(s->transfer(dev, tx, rx, sizeof(tx), 10000u) == HDF_OK, "传输失败");

    CHECK(s->cs(dev, 1) == HDF_OK, "拉高 CS 失败");
    CHECK(hdf_host_spi_last_cs() == 1, "CS 未拉高");
    CHECK(hdf_host_spi_cs_changes() == 2u, "CS 翻转次数应为 2，实为 %u",
          (unsigned)hdf_host_spi_cs_changes());
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_param_guard(void)
{
    t_begin("T5 参数边界");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const spi_ops_t *s = spi_ops();
    hdf_device_t dev = hdf_device_get_role("spi.main");
    CHECK(s != NULL && dev != NULL, "取设备/ops 失败");

    uint8_t buf[2] = { 0 };

    CHECK(s->transfer(dev, buf, buf, 0, 10000u) == HDF_OK, "零长度应直接成功");
    CHECK(s->transfer(dev, NULL, NULL, 2, 10000u) == HDF_E_INVAL, "双 NULL 未拦住");
    CHECK(s->transfer(dev, buf, buf, 4097u, 10000u) == HDF_E_INVAL, "超长未拦住");
    CHECK(s->transfer(NULL, buf, buf, 2, 10000u) == HDF_E_INVAL, "NULL 设备未拦住");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_fail_inject(void)
{
    t_begin("T6 故障注入：错误透传");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const spi_ops_t *s = spi_ops();
    hdf_device_t dev = hdf_device_get_role("spi.main");
    CHECK(s != NULL && dev != NULL, "取设备/ops 失败");

    uint8_t tx[2] = { 0x05, 0x00 };
    uint8_t rx[2] = { 0 };

    hdf_host_spi_fail_next(1);
    CHECK(s->transfer(dev, tx, rx, sizeof(tx), 10000u) == HDF_E_IO, "注入失败未返回 E_IO");
    CHECK(s->transfer(dev, tx, rx, sizeof(tx), 10000u) == HDF_OK, "恢复后仍失败");
    (void)hdf_device_put(dev);

    t_pass();
}

int main(void)
{
    printf("=== SPI 控制器验证（6 类外设之一）===\n");
    printf("注意：时钟极性/相位与建立时间需上板用逻辑分析仪确认\n\n");

    test_bringup();
    test_transfer_no_device();
    test_transfer_with_model();
    test_cs_sequence();
    test_param_guard();
    test_fail_inject();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
