/*
 * gpio_core.c —— GPIO 平台核心（OS 无关、MCU 无关）
 *
 * 分两层，与 02 §2.1 的四层驱动模型对应：
 *   gpio_core.c（本文件）  —— 事务语义、模式/上下拉映射、错误映射
 *   platform/mcu 下各 mcu_gpio_ll.c —— 只操作寄存器，实现 gpio_ll_ops_t
 *
 * 本文件不得出现任何 OS 头文件；也不得直接操作寄存器。
 */

#include <string.h>

#include "hdf_internal.h"

/* LL 实现由 platform/mcu 绑定，整个系统只有一份 */
static const gpio_ll_ops_t *g_ll;
static void                *g_hw;

int hdf_gpio_set_ll(const gpio_ll_ops_t *ll, void *hw)
{
    if (ll == NULL || ll->write == NULL || ll->read == NULL || ll->set_dir == NULL)
        return HDF_E_INVAL;
    g_ll = ll;
    g_hw = hw;
    /* V0.2：同时登记到统一 LL 表，供 hdf_bus 与诊断使用（保持旧 API 不变） */
    (void)hdf_ll_bind(HDF_IFACE_GPIO, (const void *)ll, hw);
    return HDF_OK;
}

const gpio_ll_ops_t *hdf_gpio_ll_get(void **hw_out)
{
    if (hw_out != NULL) *hw_out = g_hw;
    return g_ll;
}

/* ─────────────────────────── 引脚设备 ─────────────────────────── */

/* 每个 GPIO 设备一份私有数据；静态池，零 malloc（H2） */
#define GPIO_MAX_PINS 16

typedef struct {
    const hdf_gpio_cfg_t *cfg;
    uint8_t               used;
} gpio_pin_priv_t;

static gpio_pin_priv_t g_pins[GPIO_MAX_PINS];

static gpio_pin_priv_t *pin_alloc(void)
{
    for (int i = 0; i < GPIO_MAX_PINS; i++) {
        if (!g_pins[i].used) {
            g_pins[i].used = 1;
            g_pins[i].cfg  = NULL;
            return &g_pins[i];
        }
    }
    return NULL;
}

static void pin_free(gpio_pin_priv_t *p)
{
    if (p != NULL) p->used = 0;
}

static int gpio_pin_bind(hdf_device_t dev)
{
    if (dev == NULL || dev->desc == NULL) return HDF_E_INVAL;

    const hdf_gpio_cfg_t *cfg = (const hdf_gpio_cfg_t *)dev->desc->config;
    if (cfg == NULL) {
        HDF_LOG_E("gpio bind: %s 缺少 config（需要 hdf_gpio_cfg_t）",
                  (dev->desc->path != NULL) ? dev->desc->path : "?");
        return HDF_E_INVAL;
    }
    if (g_ll == NULL) {
        HDF_LOG_E("gpio bind: 未绑定 LL 实现（hdf_gpio_set_ll 未调用）");
        return HDF_E_NODEV;
    }

    gpio_pin_priv_t *p = pin_alloc();
    if (p == NULL) return HDF_E_NOMEM;
    p->cfg = cfg;

    dev->priv         = p;
    dev->service_ops  = NULL;      /* init 后再挂，避免未初始化就被取到 */
    dev->service_type = HDF_IFACE_GPIO;
    dev->service_abi  = HDF_ABI_GPIO;
    dev->caps         = g_ll->caps;   /* B3：能力位由 LL 声明，core 只转达 */
    return HDF_OK;
}

static int gpio_pin_init(hdf_device_t dev)
{
    gpio_pin_priv_t *p = (gpio_pin_priv_t *)dev->priv;
    if (p == NULL || p->cfg == NULL) return HDF_E_STATE;

    int rc = g_ll->set_dir(g_hw, p->cfg->pin, (p->cfg->mode == HDF_GPIO_OUT) ? 1 : 0);
    if (rc != HDF_OK) return rc;

    if (g_ll->set_pull != NULL) {
        rc = g_ll->set_pull(g_hw, p->cfg->pin, p->cfg->pull);
        if (rc != HDF_OK) return rc;
    }

    /* 输出引脚初始化为低，避免上电瞬间乱跳 */
    if (p->cfg->mode == HDF_GPIO_OUT)
        return g_ll->write(g_hw, p->cfg->pin, 0);
    return HDF_OK;
}

static void gpio_pin_release(hdf_device_t dev)
{
    if (dev == NULL) return;
    pin_free((gpio_pin_priv_t *)dev->priv);
    dev->priv = NULL;
}

/* ─────────── 对外 ops ─────────── */

static int gpio_op_config(hdf_device_t dev, uint8_t mode, uint8_t pull)
{
    gpio_pin_priv_t *p = (dev != NULL) ? (gpio_pin_priv_t *)dev->priv : NULL;
    if (p == NULL || p->cfg == NULL) return HDF_E_INVAL;

    int rc = g_ll->set_dir(g_hw, p->cfg->pin, (mode == HDF_GPIO_OUT) ? 1 : 0);
    if (rc != HDF_OK) return rc;
    if (g_ll->set_pull != NULL)
        return g_ll->set_pull(g_hw, p->cfg->pin, pull);
    return HDF_OK;
}

static int gpio_op_write(hdf_device_t dev, uint8_t level)
{
    gpio_pin_priv_t *p = (dev != NULL) ? (gpio_pin_priv_t *)dev->priv : NULL;
    if (p == NULL || p->cfg == NULL) return HDF_E_INVAL;
    return g_ll->write(g_hw, p->cfg->pin, (level != 0) ? 1 : 0);
}

static int gpio_op_read(hdf_device_t dev, uint8_t *level)
{
    gpio_pin_priv_t *p = (dev != NULL) ? (gpio_pin_priv_t *)dev->priv : NULL;
    if (p == NULL || p->cfg == NULL || level == NULL) return HDF_E_INVAL;
    return g_ll->read(g_hw, p->cfg->pin, level);
}

static int gpio_op_toggle(hdf_device_t dev)
{
    uint8_t v = 0;
    int rc = gpio_op_read(dev, &v);
    if (rc != HDF_OK) return rc;
    return gpio_op_write(dev, (v != 0) ? 0 : 1);
}

static const gpio_ops_t g_gpio_ops = {
    .config = gpio_op_config,
    .write  = gpio_op_write,
    .read   = gpio_op_read,
    .toggle = gpio_op_toggle,
};

/* bind 里先不挂 ops，init 成功后由驱动框架再取。
   为简化，这里在 bind 末尾就把 ops 挂上（结构体初始化已完成），
   但设备状态仍是 BOUND，服务取用会被 service_check 拦下。 */
static int gpio_pin_bind_entry(hdf_device_t dev)
{
    int rc = gpio_pin_bind(dev);
    if (rc == HDF_OK) dev->service_ops = &g_gpio_ops;
    return rc;
}

const hdf_driver_entry_t hdf_driver_gpio_pin = {
    .name    = "gpio_pin",
    .bind    = gpio_pin_bind_entry,
    .init    = gpio_pin_init,
    .release = gpio_pin_release,
};
