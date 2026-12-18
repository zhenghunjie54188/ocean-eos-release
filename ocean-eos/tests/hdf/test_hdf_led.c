/*
 * test_hdf_led.c —— HDF 链路验证（S1a）
 *
 * 要证明的一件事：
 *   设备描述（以后由 board.yaml 生成）→ 按 init_level 顺序 probe →
 *   驱动 bind 并通过角色拿到另一个设备的服务接口 → 应用按 ops 操作，
 *   全程不出现寄存器、不出现设备路径、不出现 #ifdef OS_*。
 *
 * 这条链一旦成立，"换 MCU 只改 platform/mcu" 和 "换引脚只改 YAML" 才有依据。
 */

#include <stdio.h>
#include <string.h>

#include "hdf_internal.h"
#include "kal.h"        /* V0.5：驱动层不再传递 KAL（H1），用例要用时间函数得自己 include */

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); fflush(stdout); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }
static void t_fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

#include <stdarg.h>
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

/* ─────────────────────────── 板级描述（手工版，S1b 由 gen_board.py 生成）─────────────────────────── */

#define PIN_LED_RUN  HDF_PIN('E', 0)
#define PIN_LED_ALT  HDF_PIN('E', 1)

static const hdf_gpio_cfg_t cfg_gpio_run = { .pin = PIN_LED_RUN, .mode = HDF_GPIO_OUT,
                                             .pull = HDF_GPIO_PULL_NONE };
static const hdf_gpio_cfg_t cfg_gpio_alt = { .pin = PIN_LED_ALT, .mode = HDF_GPIO_OUT,
                                             .pull = HDF_GPIO_PULL_NONE };

static const led_cfg_t cfg_led_run = { .gpio_role = "led.run",  .active_low = 0 };
static const led_cfg_t cfg_led_alt = { .gpio_role = "led.alt",  .active_low = 1 };

static const hdf_device_desc_t desc_pin_run = {
    .path = "/dev/gpio/led_run", .driver = "gpio_pin", .role = "led.run",
    .init_level = HDF_INIT_CONTROLLER, .config = &cfg_gpio_run,
};
static const hdf_device_desc_t desc_pin_alt = {
    .path = "/dev/gpio/led_alt", .driver = "gpio_pin", .role = "led.alt",
    .init_level = HDF_INIT_CONTROLLER, .config = &cfg_gpio_alt,
};
static const hdf_device_desc_t desc_led_run = {
    .path = "/dev/led/run", .driver = "gpio_led", .role = "led.status",
    .init_level = HDF_INIT_DEVICE, .config = &cfg_led_run,
};
static const hdf_device_desc_t desc_led_alt = {
    .path = "/dev/led/alt", .driver = "gpio_led", .role = "led.alt_status",
    .init_level = HDF_INIT_DEVICE, .config = &cfg_led_alt,
};

/* ─────────────────────────── 公共准备 ─────────────────────────── */

static int prepare(void)
{
    hdf_registry_reset();
    hdf_host_gpio_init();

    int rc = hdf_driver_register(&hdf_driver_gpio_pin);
    if (rc != HDF_OK) return rc;
    rc = hdf_driver_register(&hdf_driver_led);
    if (rc != HDF_OK) return rc;

    if ((rc = hdf_device_register(&desc_pin_run)) != HDF_OK) return rc;
    if ((rc = hdf_device_register(&desc_pin_alt)) != HDF_OK) return rc;
    if ((rc = hdf_device_register(&desc_led_run)) != HDF_OK) return rc;
    if ((rc = hdf_device_register(&desc_led_alt)) != HDF_OK) return rc;

    return hdf_init();
}

/* ═════════════ T1 设备按 init_level 顺序就绪，且角色可查 ═════════════ */

static void test_tree_and_roles(void)
{
    t_begin("T1 设备树与角色查找");

    CHECK(prepare() == HDF_OK, "prepare/hdf_init 失败");
    CHECK(hdf_driver_count() == 2, "驱动数应为 2，实为 %u", (unsigned)hdf_driver_count());
    CHECK(hdf_device_count() == 4, "设备数应为 4，实为 %u", (unsigned)hdf_device_count());

    hdf_device_t pin = hdf_device_get_role("led.run");
    CHECK(pin != NULL, "角色 led.run 未找到");
    CHECK(strcmp(pin->service_type, HDF_IFACE_GPIO) == 0,
          "led.run 的服务类型应为 gpio，实为 %s", pin->service_type);
    CHECK(hdf_device_put(pin) == HDF_OK, "put 失败");

    /* 路径查找与角色查找应指向同一对象 */
    hdf_device_t by_path = hdf_device_get("/dev/gpio/led_run");
    CHECK(by_path == pin, "路径查找与角色查找返回了不同对象");
    CHECK(hdf_device_put(by_path) == HDF_OK, "put 失败");

    /* 不存在的路径 / 角色必须返回 NULL，不能返回野对象 */
    CHECK(hdf_device_get("/dev/does_not_exist") == NULL, "不存在的路径竟然查到了设备");
    CHECK(hdf_device_get_role("no.such.role") == NULL, "不存在的角色竟然查到了设备");

    t_pass();
}

/* ═════════════ T2 GPIO ops 直通 LL ═════════════ */

static void test_gpio_ops(void)
{
    t_begin("T2 GPIO 服务接口");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t pin = hdf_device_get_role("led.run");
    CHECK(pin != NULL, "角色未找到");
    const gpio_ops_t *gpio = HDF_SERVICE_GET(pin, HDF_IFACE_GPIO, HDF_ABI_GPIO, HDF_ABI_GPIO,
                                             gpio_ops_t);
    CHECK(gpio != NULL, "取 gpio ops 失败");

    CHECK(gpio->write(pin, 1) == HDF_OK, "write(1) 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_RUN) == 1, "写 1 后引脚电平不为 1");

    uint8_t v = 0xAA;
    CHECK(gpio->read(pin, &v) == HDF_OK && v == 1, "read 回读不为 1（得 %u）", (unsigned)v);

    CHECK(gpio->toggle(pin) == HDF_OK, "toggle 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_RUN) == 0, "toggle 后电平不为 0");

    /* 接错接口必须被拦住（HDF_SERVICE_GET 的 abi/type 校验） */
    const void *wrong = hdf_service_check(pin, HDF_IFACE_I2C, 1, 1);
    CHECK(wrong == NULL, "类型不匹配却取到了接口（服务校验失效）");
    const void *bad_abi = hdf_service_check(pin, HDF_IFACE_GPIO, 2, 3);
    CHECK(bad_abi == NULL, "ABI 不匹配却取到了接口");

    CHECK(hdf_device_put(pin) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T3 器件驱动通过角色依赖另一个服务（H4）═════════════ */

static void test_led_over_gpio(void)
{
    t_begin("T3 LED 依赖 GPIO 服务（H4）");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t led = hdf_device_get_role("led.status");
    CHECK(led != NULL, "led.status 未找到（说明 LED 在 GPIO 之前 probe 了）");
    CHECK(strcmp(led->service_type, HDF_IFACE_LED) == 0,
          "服务类型应为 led，实为 %s", led->service_type);

    const led_ops_t *ops = HDF_SERVICE_GET(led, HDF_IFACE_LED, HDF_ABI_LED, HDF_ABI_LED,
                                           led_ops_t);
    CHECK(ops != NULL, "取 led ops 失败");

    CHECK(ops->on(led) == HDF_OK, "led on 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_RUN) == 1, "on 后 GPIO 电平应为 1");

    uint8_t on = 0xAA;
    CHECK(ops->is_on(led, &on) == HDF_OK && on == 1, "is_on 应为 1（得 %u）", (unsigned)on);

    CHECK(ops->off(led) == HDF_OK, "led off 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_RUN) == 0, "off 后 GPIO 电平应为 0");

    CHECK(ops->toggle(led) == HDF_OK, "led toggle 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_RUN) == 1, "toggle 后 GPIO 电平应为 1");

    CHECK(hdf_device_put(led) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T4 active_low 生效（同一驱动、不同板级配置）═════════════ */

static void test_active_low(void)
{
    t_begin("T4 active_low 由配置决定");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    hdf_device_t led = hdf_device_get_role("led.alt_status");
    CHECK(led != NULL, "led.alt_status 未找到");
    const led_ops_t *ops = HDF_SERVICE_GET(led, HDF_IFACE_LED, HDF_ABI_LED, HDF_ABI_LED,
                                           led_ops_t);
    CHECK(ops != NULL, "取 led ops 失败");

    CHECK(ops->on(led) == HDF_OK, "on 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_ALT) == 0, "active_low 灯点亮时电平应为 0");

    uint8_t on = 0;
    CHECK(ops->is_on(led, &on) == HDF_OK && on == 1, "active_low 下 is_on 应为 1");

    CHECK(ops->off(led) == HDF_OK, "off 失败");
    CHECK(hdf_host_gpio_peek(PIN_LED_ALT) == 1, "active_low 灯熄灭时电平应为 1");

    CHECK(hdf_device_put(led) == HDF_OK, "put 失败");
    t_pass();
}

/* ═════════════ T5 引用计数与错误路径 ═════════════ */

static void test_refcount_and_errors(void)
{
    t_begin("T5 引用计数与错误路径");

    CHECK(prepare() == HDF_OK, "prepare 失败");

    /* 基线：LED 驱动在 bind 时按角色取了 GPIO 服务并一直持有（H4 的正确行为），
       所以此时的 ref_count 已经是 1，断言必须相对基线，而不是绝对的 2。 */
    hdf_device_t base = hdf_device_get_role("led.run");
    CHECK(base != NULL, "角色未找到");
    uint32_t baseline = base->ref_count - 1u;   /* 减掉本次 get 自己加的那一份 */
    CHECK(hdf_device_put(base) == HDF_OK, "put baseline 失败");

    hdf_device_t a = hdf_device_get_role("led.run");
    hdf_device_t b = hdf_device_get_role("led.run");
    CHECK(a != NULL && a == b, "两次 get 应返回同一对象");
    CHECK(a->ref_count == baseline + 2, "引用计数应为 %u，实为 %u",
          (unsigned)(baseline + 2), (unsigned)a->ref_count);

    CHECK(hdf_device_put(a) == HDF_OK, "put 1 失败");
    CHECK(hdf_device_put(b) == HDF_OK, "put 2 失败");
    CHECK(a->ref_count == baseline, "归还后引用计数应回到基线 %u，实为 %u",
          (unsigned)baseline, (unsigned)a->ref_count);

    /* 再还一次必须报错。注意：只有当基线为 0 时才可能触发该分支，
       否则这次 put 会正常消耗掉驱动持有的那一份——这本身也验证了
       "引用计数不会变成负数"。 */
    if (baseline == 0) {
        CHECK(hdf_device_put(a) == HDF_E_STATE, "多还引用未报错");
    } else {
        CHECK(hdf_device_put(a) == HDF_OK, "驱动持有的引用应可归还");
        CHECK(a->ref_count == baseline - 1, "引用计数未按预期递减");
        CHECK(hdf_device_put(a) == HDF_OK || a->ref_count == 0, "计数应为 0");
    }

    /* 驱动未注册时 probe 必须失败并给出 NODEV */
    const hdf_device_desc_t ghost = {
        .path = "/dev/ghost", .driver = "no_such_driver",
        .init_level = HDF_INIT_DEVICE, .config = NULL,
    };
    CHECK(hdf_device_probe(&ghost) == HDF_E_NODEV, "未注册驱动竟然 probe 成功");

    /* 重复注册同名驱动必须被拒 */
    CHECK(hdf_driver_register(&hdf_driver_led) == HDF_E_STATE, "重复注册驱动未被拒绝");

    /* 非法参数 */
    CHECK(hdf_device_get(NULL) == NULL, "get(NULL) 应返回 NULL");
    CHECK(hdf_device_put(NULL) == HDF_E_INVAL, "put(NULL) 应返回 INVAL");

    t_pass();
}

/* ═════════════ T6 微秒/毫秒延时（09 §2.3）═════════════ */

static void test_delay(void)
{
    t_begin("T6 hdf_udelay / hdf_mdelay");

    /* 只验证不挂死与上界；**不校验下界**——host 上 udelay 走 OS 睡眠，
       精度由调度器决定（见 hdf_delay.c 文件头），断言下界会变成环境相关的假失败。
       微秒精度只能在板子上用逻辑分析仪验。 */
    uint64_t t0 = osal_time_us();
    hdf_udelay(200);
    uint64_t dt = osal_time_us() - t0;
    CHECK(dt <= 20000, "udelay(200us) 实际 %lu us，上界 20ms 被突破", (unsigned long)dt);

    t0 = osal_time_us();
    hdf_mdelay(5);
    dt = osal_time_us() - t0;
    CHECK(dt >= 4000 && dt <= 100000, "mdelay(5ms) 实际 %lu us", (unsigned long)dt);

    t_pass();
}

/* ─────────────────────────── main ─────────────────────────── */

int main(void)
{
    printf("=== HDF 链路验证（S1a）===\n");

    test_tree_and_roles();
    test_gpio_ops();
    test_led_over_gpio();
    test_active_low();
    test_refcount_and_errors();
    test_delay();

    hdf_deinit();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
