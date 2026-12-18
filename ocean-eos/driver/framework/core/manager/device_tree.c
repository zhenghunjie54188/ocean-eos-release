/*
 * device_tree.c —— 设备查找与引用计数
 *
 * 设备路径是扁平字符串，用 . 与 / 表达层级（02 §2.4）：
 *   /dev/gpio/led_run
 *   /dev/i2c0/sht30@0x44
 *
 * 引用计数必须有（02 §2.4 末尾）：器件驱动使用期间，上层若重载驱动，
 * 无引用计数会导致 UAF。MCU 上虽少见热插拔，但 OTA 后重载是真实场景。
 */

#include <string.h>

#include "hdf_internal.h"

/* 说明：设备对象池在 registry.c，这里通过遍历全部槽位实现查找。
   槽位数量上限很小（HDF_MAX_DEVICES），线性扫描比维护索引更不容易出错。 */

static int str_eq(const char *a, const char *b)
{
    return (a != NULL && b != NULL && strcmp(a, b) == 0);
}

static hdf_device_t take(struct hdf_device *d)
{
    if (d == NULL) return NULL;
    if (d->state != HDF_DEV_READY) return NULL;    /* 未就绪的设备不对外发放 */
    drv_crit_key_t k = drv_crit_enter();
    d->ref_count++;
    drv_crit_exit(k);
    return d;
}

hdf_device_t hdf_device_get(const char *path)
{
    if (path == NULL) return NULL;

    for (struct hdf_device *d = hdf_device_pool_first(); d != NULL;
         d = hdf_device_pool_next(d)) {
        if (!hdf_device_is_used(d)) continue;
        if (d->desc != NULL && str_eq(d->desc->path, path))
            return take(d);
    }
    return NULL;
}

hdf_device_t hdf_device_get_role(const char *role)
{
    if (role == NULL) return NULL;

    for (struct hdf_device *d = hdf_device_pool_first(); d != NULL;
         d = hdf_device_pool_next(d)) {
        if (!hdf_device_is_used(d)) continue;
        if (d->desc != NULL && str_eq(d->desc->role, role))
            return take(d);
    }
    return NULL;
}

hdf_device_t hdf_device_find_first(const char *service_type)
{
    if (service_type == NULL) return NULL;

    for (struct hdf_device *d = hdf_device_pool_first(); d != NULL;
         d = hdf_device_pool_next(d)) {
        if (!hdf_device_is_used(d)) continue;
        /* V0.4 W3：未发布的设备不参与服务发现（所属 host 的 policy = NONE）。
           按路径/角色仍能取到——那是"明确知道自己在用什么"的场景。 */
        if (!d->published) continue;
        if (str_eq(d->service_type, service_type))
            return take(d);
    }
    return NULL;
}

int hdf_device_put(hdf_device_t dev)
{
    if (dev == NULL) return HDF_E_INVAL;

    drv_crit_key_t k = drv_crit_enter();
    if (dev->ref_count == 0) {
        drv_crit_exit(k);
        return HDF_E_STATE;             /* 多还了：说明调用方逻辑错 */
    }
    dev->ref_count--;
    drv_crit_exit(k);
    return HDF_OK;
}

const void *hdf_device_ops(hdf_device_t dev)
{
    return (dev != NULL) ? dev->service_ops : NULL;
}

/*
 * 能力位查询（V0.2）。
 * 未声明返回 0 是**正常**结果，不是错误——能力位是可选信息，
 * 上层必须把 0 当作"不保证扩展模式"，而不是"没有能力"。
 */
uint32_t hdf_device_caps(hdf_device_t dev)
{
    return (dev != NULL) ? dev->caps : 0u;
}

/* ─────────────────────────── 逻辑 Host 查询（V0.4 W3）─────────────────────────── */

const char *hdf_device_host_name(hdf_device_t dev)
{
    if (dev == NULL) return NULL;
    return (dev->host != NULL) ? dev->host->name : "host.default";
}

uint8_t hdf_device_published(hdf_device_t dev)
{
    return (dev != NULL) ? dev->published : 0u;
}
