/*
 * test_hdf_host.c —— 逻辑 Host 聚合与服务发布策略（V0.4 W3）
 *
 * 要证明三件事，对应 H3 与 §4.3：
 *   1. 设备按控制器类聚合到 host：一类控制器一个 host，器件跟控制器走
 *   2. host 内按 init_level probe（器件晚于控制器），host 之间按注册顺序
 *   3. policy 决定"服务是否可被发现"：NONE 时 find_first 看不到，
 *      但按角色仍可取到（sht30 走的就是角色，不靠服务发现）
 *
 * 这里不用 board/gen 的产物：用例要能定义自己的一套 host，
 * 否则测的是"某个板的 YAML"而不是"host 机制"。
 */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hdf_internal.h"

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }

static void t_fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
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

/* ─────────────────────────── 设备与 host ─────────────────────────── */

#define PIN_LED_RUN HDF_PIN('E', 0)

static const hdf_gpio_cfg_t cfg_pin = { .pin = PIN_LED_RUN, .mode = HDF_GPIO_OUT,
                                        .pull = HDF_GPIO_PULL_NONE };
static const led_cfg_t      cfg_led = { .gpio_role = "led.run", .active_low = 0 };

static const hdf_device_desc_t desc_pin = {
    .path = "/dev/gpio/led_run", .driver = "gpio_pin", .role = "led.run",
    .init_level = HDF_INIT_CONTROLLER, .config = &cfg_pin,
};
static const hdf_device_desc_t desc_led = {
    .path = "/dev/led/run", .driver = "gpio_led", .role = "led.status",
    .init_level = HDF_INIT_DEVICE, .config = &cfg_led,
};
static const hdf_device_desc_t desc_flash = {
    .path = "/dev/flash0", .driver = "flash", .role = "storage.main",
    .init_level = HDF_INIT_STORAGE, .config = NULL,
};

static const hdf_device_desc_t gpio_devices[] = { desc_pin, desc_led };
static const hdf_device_desc_t storage_devices[] = { desc_flash };

/* gpio host 公开；storage host 不发布 —— 两种策略各一个，才测得出差别 */
static const hdf_host_t host_gpio = {
    .name = "host.gpio", .controller_class = HDF_IFACE_GPIO,
    .devices = gpio_devices, .device_count = 2u, .policy = HDF_POLICY_PUBLIC,
};
static const hdf_host_t host_storage = {
    .name = "host.storage", .controller_class = HDF_IFACE_FLASH,
    .devices = storage_devices, .device_count = 1u, .policy = HDF_POLICY_NONE,
};

static int prepare(void)
{
    hdf_registry_reset();
    hdf_host_gpio_init();

    int rc = hdf_driver_register(&hdf_driver_gpio_pin);
    if (rc != HDF_OK) return rc;
    rc = hdf_driver_register(&hdf_driver_led);
    if (rc != HDF_OK) return rc;
    rc = hdf_driver_register(&hdf_driver_flash);
    if (rc != HDF_OK) return rc;

    rc = hdf_host_register(&host_gpio);
    if (rc != HDF_OK) return rc;
    rc = hdf_host_register(&host_storage);
    if (rc != HDF_OK) return rc;

    return hdf_devmgr_init();
}

/* ═════════════ T1 Host 聚合与设备归属 ═════════════ */

static void test_host_aggregation(void)
{
    t_begin("T1 Host 聚合与设备归属");

    CHECK(prepare() == HDF_OK, "prepare/hdf_devmgr_init 失败");

    CHECK(hdf_host_count() == 2, "host 数应为 2，实为 %u", (unsigned)hdf_host_count());
    CHECK(hdf_host_at(0) != NULL && strcmp(hdf_host_at(0)->name, "host.gpio") == 0,
          "host 顺序应与注册顺序一致（0 应为 host.gpio）");
    CHECK(hdf_host_at(1) != NULL && strcmp(hdf_host_at(1)->name, "host.storage") == 0,
          "host_at(1) 应为 host.storage");
    CHECK(hdf_host_at(9) == NULL, "越界索引应返回 NULL");

    /* host 注册同时登记了设备：3 个描述、3 个就绪对象 */
    CHECK(hdf_device_count() == 3, "设备数应为 3，实为 %u", (unsigned)hdf_device_count());

    hdf_device_t led = hdf_device_get_role("led.status");
    CHECK(led != NULL, "led.status 未找到（说明器件 probe 早于它依赖的 GPIO）");
    CHECK(strcmp(hdf_device_host_name(led), "host.gpio") == 0,
          "LED 应归属 host.gpio，实为 %s", hdf_device_host_name(led));
    CHECK(hdf_device_put(led) == HDF_OK, "put 失败");

    hdf_device_t flash = hdf_device_get_role("storage.main");
    CHECK(flash != NULL, "storage.main 未找到");
    CHECK(strcmp(hdf_device_host_name(flash), "host.storage") == 0,
          "flash 应归属 host.storage，实为 %s", hdf_device_host_name(flash));
    CHECK(hdf_device_put(flash) == HDF_OK, "put 失败");

    t_pass();
}

/* ═════════════ T2 服务发布策略 ═════════════ */

static void test_policy(void)
{
    t_begin("T2 policy：NONE 不参与服务发现，PUBLIC 参与");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    /* PUBLIC host：按服务类型能找到 */
    hdf_device_t by_svc = hdf_device_find_first(HDF_IFACE_GPIO);
    CHECK(by_svc != NULL, "PUBLIC host 的设备却查不到服务类型");
    CHECK(hdf_device_published(by_svc) == 1u, "PUBLIC host 的设备 published 应为 1");
    CHECK(hdf_device_put(by_svc) == HDF_OK, "put 失败");

    /* NONE host：服务发现看不到 */
    CHECK(hdf_device_find_first(HDF_IFACE_FLASH) == NULL,
          "policy=NONE 的设备竟出现在服务发现里");

    /* 但按角色仍然取得到 —— 这是 sht30 拿 i2c 的方式 */
    hdf_device_t flash = hdf_device_get_role("storage.main");
    CHECK(flash != NULL, "policy 不应影响按角色查找");
    CHECK(hdf_device_published(flash) == 0u, "NONE host 的设备 published 应为 0");
    CHECK(hdf_service_check(flash, HDF_IFACE_FLASH, HDF_ABI_FLASH, HDF_ABI_FLASH) != NULL,
          "按角色取到的设备应能用服务接口（策略只管发现，不管使用）");
    CHECK(hdf_device_put(flash) == HDF_OK, "put 失败");

    t_pass();
}

/* ═════════════ T3 注册参数与回滚 ═════════════ */

static void test_register_rules(void)
{
    t_begin("T3 Host 注册校验与回滚");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    /* 重名 */
    CHECK(hdf_host_register(&host_gpio) == HDF_E_STATE, "重名 host 未被拒绝");

    /* 空名 / 非法 policy / device_count>0 但 devices 为 NULL */
    const hdf_host_t no_name = { .name = NULL, .devices = NULL, .device_count = 0u,
                                 .policy = HDF_POLICY_PUBLIC };
    CHECK(hdf_host_register(&no_name) == HDF_E_INVAL, "空名 host 未被拒绝");

    const hdf_host_t bad_policy = { .name = "host.bad", .devices = NULL, .device_count = 0u,
                                    .policy = 7u };
    CHECK(hdf_host_register(&bad_policy) == HDF_E_INVAL, "非法 policy 未被拒绝");

    const hdf_host_t no_devs = { .name = "host.null", .devices = NULL, .device_count = 2u,
                                 .policy = HDF_POLICY_PUBLIC };
    CHECK(hdf_host_register(&no_devs) == HDF_E_INVAL, "device_count 与 devices 不一致未被拒绝");

    /* 回滚：第 2 个设备非法时，整个 host 不得留下半个 */
    const hdf_device_desc_t bad_desc = {
        .path = NULL, .driver = "gpio_pin", .init_level = HDF_INIT_CONTROLLER,
    };
    const hdf_device_desc_t two_bad[] = { desc_pin, bad_desc };
    const hdf_host_t partial = { .name = "host.partial", .controller_class = HDF_IFACE_GPIO,
                                 .devices = two_bad, .device_count = 2u,
                                 .policy = HDF_POLICY_PUBLIC };

    uint32_t hosts_before = hdf_host_count();
    uint32_t descs_before = hdf_device_count();
    CHECK(hdf_host_register(&partial) == HDF_E_INVAL, "含非法设备的 host 未被拒绝");
    CHECK(hdf_host_count() == hosts_before, "失败的 host 竟然登记成功了");
    CHECK(hdf_device_count() == descs_before, "回滚不彻底：设备表被写进了半个 host");

    t_pass();
}

/* ═════════════ T4 未走 host 的设备仍可用（兼容路径）═════════════ */

static void test_default_host(void)
{
    t_begin("T4 未经 host 注册的设备落在 host.default");

    hdf_registry_reset();
    hdf_host_gpio_init();
    CHECK(hdf_driver_register(&hdf_driver_gpio_pin) == HDF_OK, "注册驱动失败");
    CHECK(hdf_driver_register(&hdf_driver_led) == HDF_OK, "注册驱动失败");

    /* 老路径：hdf_device_register + hdf_init（二十多个既有用例都这么写） */
    CHECK(hdf_device_register(&desc_pin) == HDF_OK, "注册设备失败");
    CHECK(hdf_device_register(&desc_led) == HDF_OK, "注册设备失败");
    CHECK(hdf_init() == HDF_OK, "hdf_init（= hdf_devmgr_init）失败");

    hdf_device_t led = hdf_device_get_role("led.status");
    CHECK(led != NULL, "默认 host 下的设备查不到");
    CHECK(strcmp(hdf_device_host_name(led), "host.default") == 0,
          "应归入 host.default，实为 %s", hdf_device_host_name(led));
    CHECK(hdf_device_published(led) == 1u, "默认 host 必须是 PUBLIC，否则老用例集体失效");
    CHECK(hdf_device_put(led) == HDF_OK, "put 失败");

    /* 兜底：register 之后仍能取到，说明 host_count=0 时不会漏设备 */
    CHECK(hdf_host_count() == 0u, "未注册 host 时计数应为 0");

    t_pass();
}

int main(void)
{
    printf("=== HDF 逻辑 Host 验证（V0.4 W3）===\n");

    test_host_aggregation();
    test_policy();
    test_register_rules();
    test_default_host();

    hdf_deinit();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
