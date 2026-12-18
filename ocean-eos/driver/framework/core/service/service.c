/*
 * service.c —— 服务接口的类型与版本校验
 *
 * 02 §2.9：void *service_ops 是 C 里无法避免的，但要加一层保护。
 * 只做一次字符串比较 + 版本区间判断，比裸 cast 多 20 行，
 * 换来"接错接口立刻报错，而不是随机崩溃"。
 */

#include <string.h>

#include "hdf_internal.h"

const void *hdf_service_check(hdf_device_t dev, const char *iface_type,
                              uint32_t abi_min, uint32_t abi_max)
{
    if (dev == NULL) return NULL;
    if (iface_type == NULL) return NULL;
    if (abi_min > abi_max) return NULL;

    if (dev->state != HDF_DEV_READY) {
        HDF_LOG_E("service_check: 设备未就绪（%s）",
                  (dev->desc != NULL && dev->desc->path != NULL) ? dev->desc->path : "?");
        return NULL;
    }

    if (dev->service_type == NULL || dev->service_ops == NULL) {
        HDF_LOG_E("service_check: 设备未提供服务接口（%s）",
                  (dev->desc != NULL && dev->desc->path != NULL) ? dev->desc->path : "?");
        return NULL;
    }

    if (strcmp(dev->service_type, iface_type) != 0) {
        HDF_LOG_E("service_check: 接口类型不符，期望 \"%s\"，实际 \"%s\"（%s）",
                  iface_type, dev->service_type,
                  (dev->desc != NULL && dev->desc->path != NULL) ? dev->desc->path : "?");
        return NULL;
    }

    if (dev->service_abi < abi_min || dev->service_abi > abi_max) {
        HDF_LOG_E("service_check: ABI 不兼容，设备 %u 不在 [%u, %u]（%s）",
                  (unsigned)dev->service_abi, (unsigned)abi_min, (unsigned)abi_max,
                  (dev->desc != NULL && dev->desc->path != NULL) ? dev->desc->path : "?");
        return NULL;
    }

    return dev->service_ops;
}
