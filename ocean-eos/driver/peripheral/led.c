/*
 * led.c —— LED 器件驱动
 *
 * 存在的意义不是"点灯"，而是**证明 H4**：
 *   器件驱动只依赖另一个服务接口（GPIO 的 ops），不直接碰控制器寄存器，
 *   也不知道自己挂在哪条总线、跑在哪个 OS 上。
 *
 * 依赖通过角色名解析（board.yaml 的 led.cfg.gpio_role），
 * 换引脚只改 YAML，本文件一行不动。
 */

#include <stddef.h>

/* V0.5：器件驱动只依赖 gpio 服务契约（H4），不需要框架内部头 */
#include "driver_framework.h"

#define LED_MAX 4

typedef struct {
    hdf_device_t     gpio_dev;
    const gpio_ops_t *gpio;
    uint8_t          active_low;
    uint8_t          used;
} led_priv_t;

static led_priv_t g_leds[LED_MAX];

static led_priv_t *led_alloc(void)
{
    for (int i = 0; i < LED_MAX; i++) {
        if (!g_leds[i].used) {
            g_leds[i].used       = 1;
            g_leds[i].gpio_dev   = NULL;
            g_leds[i].gpio       = NULL;
            g_leds[i].active_low = 0;
            return &g_leds[i];
        }
    }
    return NULL;
}

static void led_free(led_priv_t *p)
{
    if (p != NULL) p->used = 0;
}

/* ─────────── 电平换算：把"亮/灭"翻成引脚电平 ─────────── */

static uint8_t level_for(const led_priv_t *p, int on)
{
    return (uint8_t)(p->active_low ? (on ? 0 : 1) : (on ? 1 : 0));
}

static int led_write(led_priv_t *p, int on)
{
    if (p == NULL || p->gpio == NULL || p->gpio_dev == NULL) return HDF_E_STATE;
    return p->gpio->write(p->gpio_dev, level_for(p, on));
}

/* ─────────── 驱动入口 ─────────── */

static int led_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;

    const led_cfg_t *cfg = (const led_cfg_t *)dev->desc->config;
    if (cfg == NULL || cfg->gpio_role == NULL) {
        HDF_LOG_E("led bind: %s 缺少 cfg.gpio_role（换引脚只改 board.yaml）",
                  (dev->desc->path != NULL) ? dev->desc->path : "?");
        return HDF_E_INVAL;
    }

    /* H4：通过角色取 GPIO 服务，不写死设备路径 */
    hdf_device_t gpio_dev = hdf_device_get_role(cfg->gpio_role);
    if (gpio_dev == NULL) {
        HDF_LOG_E("led bind: 角色 \"%s\" 未找到（board.yaml 里没定义或初始化太晚）",
                  cfg->gpio_role);
        return HDF_E_NODEV;
    }

    const gpio_ops_t *gpio = HDF_SERVICE_GET(gpio_dev, HDF_IFACE_GPIO,
                                             HDF_ABI_GPIO, HDF_ABI_GPIO, gpio_ops_t);
    if (gpio == NULL) {
        hdf_device_put(gpio_dev);
        return HDF_E_NOOPS;
    }

    led_priv_t *p = led_alloc();
    if (p == NULL) {
        hdf_device_put(gpio_dev);
        return HDF_E_NOMEM;
    }

    p->gpio_dev   = gpio_dev;      /* 持有引用，release 时归还 */
    p->gpio       = gpio;
    p->active_low = cfg->active_low;

    dev->priv         = p;
    dev->service_type = HDF_IFACE_LED;
    dev->service_abi  = HDF_ABI_LED;
    return HDF_OK;
}

static int led_init(hdf_device_t dev)
{
    led_priv_t *p = (dev != NULL) ? (led_priv_t *)dev->priv : NULL;
    if (p == NULL) return HDF_E_STATE;
    return led_write(p, 0);        /* 初始灭，避免上电闪一下 */
}

static void led_release(hdf_device_t dev)
{
    if (dev == NULL) return;
    led_priv_t *p = (led_priv_t *)dev->priv;
    if (p != NULL) {
        if (p->gpio_dev != NULL) hdf_device_put(p->gpio_dev);
        led_free(p);
    }
    dev->priv = NULL;
}

/* ─────────── 对外 ops ─────────── */

static int led_op_on(hdf_device_t dev)
{
    led_priv_t *p = (dev != NULL) ? (led_priv_t *)dev->priv : NULL;
    return led_write(p, 1);
}

static int led_op_off(hdf_device_t dev)
{
    led_priv_t *p = (dev != NULL) ? (led_priv_t *)dev->priv : NULL;
    return led_write(p, 0);
}

static int led_op_is_on(hdf_device_t dev, uint8_t *on)
{
    led_priv_t *p = (dev != NULL) ? (led_priv_t *)dev->priv : NULL;
    if (p == NULL || p->gpio == NULL || p->gpio_dev == NULL || on == NULL)
        return HDF_E_INVAL;

    uint8_t level = 0;
    int rc = p->gpio->read(p->gpio_dev, &level);
    if (rc != HDF_OK) return rc;

    *on = (uint8_t)(p->active_low ? (level == 0) : (level != 0));
    return HDF_OK;
}

static int led_op_toggle(hdf_device_t dev)
{
    uint8_t on = 0;
    int rc = led_op_is_on(dev, &on);
    if (rc != HDF_OK) return rc;
    return led_write((led_priv_t *)dev->priv, on ? 0 : 1);
}

static const led_ops_t g_led_ops = {
    .on      = led_op_on,
    .off     = led_op_off,
    .toggle  = led_op_toggle,
    .is_on   = led_op_is_on,
};

static int led_bind_entry(hdf_device_t dev)
{
    int rc = led_bind(dev);
    if (rc == HDF_OK) dev->service_ops = &g_led_ops;
    return rc;
}

const hdf_driver_entry_t hdf_driver_led = {
    .name    = "gpio_led",
    .bind    = led_bind_entry,
    .init    = led_init,
    .release = led_release,
};
