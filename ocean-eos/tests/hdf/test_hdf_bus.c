/*
 * test_hdf_bus.c —— 统一总线对象验证（V0.2 / W1）
 *
 * 只验证"框架自己"的行为：对象池、互斥、LL 绑定表、能力位。
 * 各外设的事务语义在 test_hdf_uart/spi/pwm/adc.c 里，不在这里重复。
 *
 * 断言的是边界而不是实现：
 *   - 槽位用完必须返回 NULL（不能静默复用正在用的对象）
 *   - 重复绑不同 LL 必须报错（否则会出现"两个驱动抢一个控制器"的静默错误）
 *   - 未初始化对象上的锁操作必须返回明确错误码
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

/* ─────────── T1 对象池：到上限返回 NULL，释放后可复用 ─────────── */

static void test_pool(void)
{
    t_begin("T1 总线对象池到上限");

    hdf_bus_reset();
    hdf_bus_t *bus[HDF_BUS_MAX];

    for (uint32_t i = 0; i < HDF_BUS_MAX; i++) {
        bus[i] = hdf_bus_alloc("b", HDF_IFACE_SPI, 1000000u);
        CHECK(bus[i] != NULL, "第 %u 个总线分配失败", (unsigned)i);
    }
    CHECK(hdf_bus_alloc("b", HDF_IFACE_SPI, 1u) == NULL, "槽位已满却分配成功");

    hdf_bus_free(bus[3]);
    hdf_bus_t *again = hdf_bus_alloc("b2", HDF_IFACE_I2C, 100000u);
    CHECK(again != NULL, "释放后槽位未回收");
    CHECK(again->speed == 100000u, "复用槽位未重置 speed");
    CHECK(hdf_bus_caps(again) == 0u, "复用槽位未重置 caps");

    hdf_bus_reset();
    t_pass();
}

/* ─────────── T2 重复绑定不同 LL 必须报错 ─────────── */

static void test_double_bind(void)
{
    t_begin("T2 重复绑定 LL 拦住");

    hdf_bus_reset();
    hdf_bus_t *bus = hdf_bus_alloc("/dev/spi0", HDF_IFACE_SPI, 1000000u);
    CHECK(bus != NULL, "分配失败");

    int dummy1 = 0, dummy2 = 0;
    CHECK(hdf_bus_bind_ll(bus, &dummy1, NULL) == HDF_OK, "首次绑定失败");
    CHECK(hdf_bus_bind_ll(bus, &dummy1, NULL) == HDF_OK, "同值重复绑定应允许");
    CHECK(hdf_bus_bind_ll(bus, &dummy2, NULL) == HDF_E_STATE, "换一个 LL 竟然绑定成功");

    hdf_bus_reset();
    t_pass();
}

/* ─────────── T3 LL 绑定表按 kind 索引 ─────────── */

static void test_ll_table(void)
{
    t_begin("T3 全局 LL 绑定表");

    hdf_bus_reset();
    int ll_a = 0, ll_b = 0;
    void *hw = NULL;

    CHECK(hdf_ll_get(HDF_IFACE_UART, NULL) == NULL, "未绑定时应返回 NULL");
    CHECK(hdf_ll_bind(HDF_IFACE_UART, &ll_a, &ll_a) == HDF_OK, "绑定失败");
    CHECK(hdf_ll_get(HDF_IFACE_UART, &hw) == &ll_a, "取回的 LL 不对");
    CHECK(hw == &ll_a, "取回的 hw 不对");

    CHECK(hdf_ll_bind(HDF_IFACE_SPI, &ll_b, NULL) == HDF_OK, "第二种 kind 绑定失败");
    CHECK(hdf_ll_get(HDF_IFACE_SPI, NULL) == &ll_b, "两种 kind 串了");

    /* 同 kind 重新绑定 = 覆盖（换 MCU 时允许） */
    CHECK(hdf_ll_bind(HDF_IFACE_UART, &ll_b, NULL) == HDF_OK, "覆盖绑定失败");
    CHECK(hdf_ll_get(HDF_IFACE_UART, NULL) == &ll_b, "覆盖未生效");

    hdf_bus_reset();
    t_pass();
}

/* ─────────── T4 未初始化对象上的锁操作 ─────────── */

static void test_lock_guard(void)
{
    t_begin("T4 未初始化总线不崩");

    hdf_bus_reset();
    CHECK(hdf_bus_lock(NULL, 1000u) == HDF_E_INVAL, "NULL 总线加锁未报错");
    CHECK(hdf_bus_unlock(NULL) == HDF_E_INVAL, "NULL 总线解锁未报错");

    hdf_bus_t ghost;
    memset(&ghost, 0, sizeof(ghost));      /* used == 0 */
    CHECK(hdf_bus_lock(&ghost, 1000u) == HDF_E_INVAL, "未分配总线加锁未报错");

    hdf_bus_t *bus = hdf_bus_alloc("/dev/i2c0", HDF_IFACE_I2C, 100000u);
    CHECK(bus != NULL, "分配失败");
    CHECK(hdf_bus_lock(bus, 100000u) == HDF_OK, "加锁失败");
    CHECK(hdf_bus_unlock(bus) == HDF_OK, "解锁失败");

    hdf_bus_reset();
    t_pass();
}

/* ─────────── T5 能力位 ─────────── */

static void test_caps(void)
{
    t_begin("T5 能力位读写");

    hdf_bus_reset();
    hdf_bus_t *bus = hdf_bus_alloc("/dev/uart0", HDF_IFACE_UART, 115200u);
    CHECK(bus != NULL, "分配失败");

    CHECK(hdf_bus_caps(bus) == 0u, "新总线 caps 应为 0（未声明）");
    hdf_bus_set_caps(bus, HDF_UART_CAP_8BIT | HDF_UART_CAP_PARITY);
    CHECK(hdf_bus_caps(bus) & HDF_UART_CAP_8BIT, "caps 未写入");
    CHECK(!(hdf_bus_caps(bus) & HDF_UART_CAP_2STOP), "未声明的位竟然置上了");

    hdf_bus_reset();
    t_pass();
}

/* ─────────── T6 设备能力位贯通（LL → core → 设备）─────────── */

static void test_device_caps(void)
{
    t_begin("T6 设备 caps 从 LL 贯通到设备");

    CHECK(hdf_device_caps(NULL) == 0u, "NULL 设备应返回 0");

    hdf_registry_reset();
    hdf_bus_reset();
    (void)hdf_bring_host_uart();

    static const hdf_uart_cfg_t cfg = { .baud = 115200, .databits = 8, .parity = 0, .stopbits = 1 };
    static const hdf_device_desc_t desc = {
        .path = "/dev/uart0", .driver = "uart", .role = "uart.console",
        .init_level = HDF_INIT_CONTROLLER, .config = &cfg,
    };

    CHECK(hdf_driver_register(&hdf_driver_uart) == HDF_OK, "注册 uart 驱动失败");
    CHECK(hdf_device_register(&desc) == HDF_OK, "注册 uart 设备失败");
    CHECK(hdf_init() == HDF_OK, "hdf_init 失败");

    hdf_device_t dev = hdf_device_get_role("uart.console");
    CHECK(dev != NULL, "角色未找到");
    CHECK(hdf_device_caps(dev) & HDF_UART_CAP_8BIT, "设备未拿到 8BIT 能力位");
    CHECK(!(hdf_device_caps(dev) & HDF_UART_CAP_FLOW), "未声明的能力位不该出现");
    CHECK(hdf_device_put(dev) == HDF_OK, "put 失败");

    t_pass();
}

int main(void)
{
    printf("=== 统一总线对象（hdf_bus）验证 ===\n\n");

    test_pool();
    test_double_bind();
    test_ll_table();
    test_lock_guard();
    test_caps();
    test_device_caps();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
