/*
 * devio.c —— HDF ops 的薄封装（见头文件说明）
 *
 * 约定：dev 必须是 fnd_devmgr_get_role() 返回且仍在有效期的句柄。
 * 每次调用都做一次 service_check，代价是一次 strcmp，换来类型/ABI 校验。
 */

#include <stddef.h>

#include "fnd_devio.h"
#include "hdf_types.h"       /* hdf_device_t / hdf_device_put */
#include "hdf_system_if.h"   /* 装配期契约：按角色取设备 */
#include "gpio_if.h"         /* gpio_ops_t */
#include "led_if.h"          /* led_ops_t */
#include "sensor_if.h"       /* sensor_ops_t */

/* fnd_dev 的内部布局在 devmgr.c 定义；这里只需要能取出 hdf_device_t */
struct fnd_dev_layout {
    hdf_device_t h;
    uint8_t      used;
};

#define TO_HDF(d) (((const struct fnd_dev_layout *)(d))->h)

static const void *ops_of(fnd_dev_t dev, const char *iface)
{
    if (dev == NULL) return NULL;
    return hdf_service_check(TO_HDF(dev), iface, 1, 0xFFFF);
}

/* ─────────── LED ─────────── */

int fnd_led_on(fnd_dev_t dev)
{
    const led_ops_t *o = (const led_ops_t *)ops_of(dev, HDF_IFACE_LED);
    if (o == NULL || o->on == NULL) return FND_E_NOOPS;
    return (o->on(TO_HDF(dev)) == HDF_OK) ? FND_OK : FND_E_STATE;
}

int fnd_led_off(fnd_dev_t dev)
{
    const led_ops_t *o = (const led_ops_t *)ops_of(dev, HDF_IFACE_LED);
    if (o == NULL || o->off == NULL) return FND_E_NOOPS;
    return (o->off(TO_HDF(dev)) == HDF_OK) ? FND_OK : FND_E_STATE;
}

int fnd_led_toggle(fnd_dev_t dev)
{
    const led_ops_t *o = (const led_ops_t *)ops_of(dev, HDF_IFACE_LED);
    if (o == NULL || o->toggle == NULL) return FND_E_NOOPS;
    return (o->toggle(TO_HDF(dev)) == HDF_OK) ? FND_OK : FND_E_STATE;
}

int fnd_led_is_on(fnd_dev_t dev, uint8_t *on)
{
    if (on == NULL) return FND_E_INVAL;
    const led_ops_t *o = (const led_ops_t *)ops_of(dev, HDF_IFACE_LED);
    if (o == NULL || o->is_on == NULL) return FND_E_NOOPS;
    return (o->is_on(TO_HDF(dev), on) == HDF_OK) ? FND_OK : FND_E_STATE;
}

/* ─────────── 传感器 ─────────── */

int fnd_sensor_read(fnd_dev_t dev, float *temp_c, float *rh)
{
    if (temp_c == NULL && rh == NULL) return FND_E_INVAL;
    const sensor_ops_t *o = (const sensor_ops_t *)ops_of(dev, HDF_IFACE_SENSOR);
    if (o == NULL || o->read == NULL) return FND_E_NOOPS;
    return (o->read(TO_HDF(dev), temp_c, rh) == HDF_OK) ? FND_OK : FND_E_STATE;
}

/* ─────────── GPIO ─────────── */

int fnd_gpio_write(fnd_dev_t dev, uint8_t level)
{
    const gpio_ops_t *o = (const gpio_ops_t *)ops_of(dev, HDF_IFACE_GPIO);
    if (o == NULL || o->write == NULL) return FND_E_NOOPS;
    return (o->write(TO_HDF(dev), level) == HDF_OK) ? FND_OK : FND_E_STATE;
}

int fnd_gpio_read(fnd_dev_t dev, uint8_t *level)
{
    if (level == NULL) return FND_E_INVAL;
    const gpio_ops_t *o = (const gpio_ops_t *)ops_of(dev, HDF_IFACE_GPIO);
    if (o == NULL || o->read == NULL) return FND_E_NOOPS;
    return (o->read(TO_HDF(dev), level) == HDF_OK) ? FND_OK : FND_E_STATE;
}

int fnd_gpio_toggle(fnd_dev_t dev)
{
    const gpio_ops_t *o = (const gpio_ops_t *)ops_of(dev, HDF_IFACE_GPIO);
    if (o == NULL || o->toggle == NULL) return FND_E_NOOPS;
    return (o->toggle(TO_HDF(dev)) == HDF_OK) ? FND_OK : FND_E_STATE;
}
