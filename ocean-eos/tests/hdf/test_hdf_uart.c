/*
 * test_hdf_uart.c —— UART 控制器验证（V0.2 / W1）
 *
 * 后端 A（真实后端）：host_uart_ll 的内存模型，断言"字节真的发出去了"。
 * 后端 B（mock/故障注入）：hdf_mock_fail_next 强制失败，断言重试与错误映射。
 *
 * 为什么两条都要：
 *   只测成功路径 → 上线遇到 NACK/FIFO 满就抓瞎；
 *   只测失败路径 → 不知道正常时到底发了什么字节。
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

static const hdf_uart_cfg_t g_cfg = {
    .baud = 115200, .databits = 8, .parity = 0, .stopbits = 1,
};

static const hdf_device_desc_t g_desc = {
    .path = "/dev/uart0", .driver = "uart", .role = "uart.console",
    .init_level = HDF_INIT_CONTROLLER, .config = &g_cfg,
};

static int prepare(void)
{
    hdf_registry_reset();
    hdf_bus_reset();
    hdf_host_uart_reset();
    (void)hdf_bring_host_uart();

    int rc = hdf_driver_register(&hdf_driver_uart);
    if (rc != HDF_OK) return rc;
    if ((rc = hdf_device_register(&g_desc)) != HDF_OK) return rc;
    return hdf_init();
}

static const uart_ops_t *uart_ops(void)
{
    hdf_device_t dev = hdf_device_get_role("uart.console");
    if (dev == NULL) return NULL;
    const uart_ops_t *u = HDF_SERVICE_GET(dev, HDF_IFACE_UART, 1, 1, uart_ops_t);
    (void)hdf_device_put(dev);   /* ops 表是静态的，句柄可以放掉 */
    return u;
}

/* ─────────────────────────── 用例 ─────────────────────────── */

static void test_bringup(void)
{
    t_begin("T1 上电与能力位");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(dev != NULL, "角色未找到");
    CHECK(strcmp(dev->service_type, HDF_IFACE_UART) == 0, "服务类型应为 uart");
    CHECK(hdf_device_caps(dev) & HDF_UART_CAP_8BIT, "未声明 8 位数据能力");
    CHECK(hdf_device_caps(dev) & HDF_UART_CAP_PARITY, "未声明校验位能力");
    CHECK(hdf_host_uart_baud() == 115200u, "初始波特率未下发（%u）",
          (unsigned)hdf_host_uart_baud());
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_write(void)
{
    t_begin("T2 整块写出（U1）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    CHECK(u != NULL, "取 ops 失败");

    const char *msg = "AT+RST\r\n";
    size_t len = strlen(msg);
    CHECK(u->write(NULL, msg, len, 10000u) == HDF_E_INVAL, "NULL 设备未拦住");

    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(dev != NULL, "角色未找到");
    CHECK(u->write(dev, msg, len, 10000u) == HDF_OK, "写失败");
    CHECK(hdf_host_uart_tx_len() == len, "发出长度不对：%u", (unsigned)hdf_host_uart_tx_len());

    char buf[32];
    size_t n = hdf_host_uart_tx_copy(buf, sizeof(buf));
    CHECK(n == len, "回读长度不对");
    CHECK(memcmp(buf, msg, len) == 0, "发出的字节与期望不符");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_write_overflow(void)
{
    t_begin("T3 缓冲区满：整块失败，不半发");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(u != NULL && dev != NULL, "取设备/ops 失败");

    static uint8_t big[2048];
    memset(big, 0xA5, sizeof(big));
    CHECK(u->write(dev, big, sizeof(big), 10000u) == HDF_OK, "写满失败");
    uint32_t full = hdf_host_uart_tx_len();
    CHECK(full == sizeof(big), "首次写入长度不对");

    CHECK(u->write(dev, "x", 1, 10000u) == HDF_E_NOMEM, "溢出未返回 NOMEM");
    CHECK(hdf_host_uart_tx_len() == full, "溢出时竟然写进去了一部分（违反 U1）");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_read_timeout(void)
{
    t_begin("T4 读超时（U2）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(u != NULL && dev != NULL, "取设备/ops 失败");

    uint8_t buf[8];
    size_t got = 1234;
    CHECK(u->read(dev, buf, sizeof(buf), 10000u, &got) == HDF_E_TIMEOUT, "空队列应返回超时");
    CHECK(got == 0, "超时时 got 应被清零，实为 %u", (unsigned)got);
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_read_partial(void)
{
    t_begin("T5 部分读：返回实际字节数");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(u != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(hdf_host_uart_inject_rx("abc", 3) == HDF_OK, "注入失败");

    uint8_t buf[8];
    memset(buf, 0, sizeof(buf));
    size_t got = 0;
    CHECK(u->read(dev, buf, sizeof(buf), 10000u, &got) == HDF_OK, "读失败");
    CHECK(got == 3, "应读到 3 字节，实为 %u", (unsigned)got);
    CHECK(memcmp(buf, "abc", 3) == 0, "读到的字节不符");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_config(void)
{
    t_begin("T6 改帧格式真的下发到控制器");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(u != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(u->config(dev, 9600u, 8u, 0u, 1u) == HDF_OK, "配置失败");
    CHECK(hdf_host_uart_baud() == 9600u, "波特率未下发（%u）", (unsigned)hdf_host_uart_baud());
    CHECK(hdf_host_uart_databits() == 8u, "数据位未下发");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_config_reject(void)
{
    t_begin("T7 非法配置不改动硬件（U3）");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(u != NULL && dev != NULL, "取设备/ops 失败");

    CHECK(u->config(dev, 9600u, 8u, 0u, 1u) == HDF_OK, "前置配置失败");

    CHECK(u->config(dev, 19200u, 4u, 0u, 1u) == HDF_E_INVAL, "数据位 4 未拦住");
    CHECK(u->config(dev, 19200u, 8u, 3u, 1u) == HDF_E_INVAL, "校验位 3 未拦住");
    CHECK(u->config(dev, 0u, 8u, 0u, 1u) == HDF_E_INVAL, "波特率 0 未拦住");
    CHECK(hdf_host_uart_baud() == 9600u, "校验失败却改了波特率（违反 U3）");
    (void)hdf_device_put(dev);

    t_pass();
}

static void test_fail_inject(void)
{
    t_begin("T8 故障注入：错误映射");

    CHECK(prepare() == HDF_OK, "prepare 失败");
    const uart_ops_t *u = uart_ops();
    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(u != NULL && dev != NULL, "取设备/ops 失败");

    hdf_host_uart_fail_next(1);
    CHECK(u->write(dev, "x", 1, 10000u) == HDF_E_IO, "注入失败未返回 E_IO");
    CHECK(u->write(dev, "x", 1, 10000u) == HDF_OK, "恢复后仍失败");
    (void)hdf_device_put(dev);

    t_pass();
}

int main(void)
{
    printf("=== UART 控制器验证（6 类外设之一）===\n");
    printf("注意：真实波形/波特率误差需上板确认，本用例只覆盖字节流与状态机\n\n");

    test_bringup();
    test_write();
    test_write_overflow();
    test_read_timeout();
    test_read_partial();
    test_config();
    test_config_reject();
    test_fail_inject();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
