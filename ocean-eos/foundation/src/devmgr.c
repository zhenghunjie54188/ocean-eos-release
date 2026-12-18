/*
 * devmgr.c —— 设备管理器：把"设备路径"翻译成"角色"
 *
 * 分层意义（04 §4.2.3）：
 *   组件与 Ability 只认角色，不认路径，也不认 hdf_device_t 类型
 *   （fnd_devmgr.h 里只有不透明句柄），所以应用层可以完全不 include hdf/。
 */

#include <string.h>

#include "fnd_devmgr.h"
#include "hdf_types.h"       /* hdf_device_t / hdf_device_put */
#include "hdf_system_if.h"   /* 装配期契约：设备枚举与按角色取 */
#include "gpio_if.h"         /* gpio_ops_t */
#include "led_if.h"          /* led_ops_t */
#include "sensor_if.h"       /* sensor_ops_t */
#include "kal.h"

#define FND_DEV_MAX 8

struct fnd_dev {
    hdf_device_t h;
    uint8_t      used;
};

static struct fnd_dev g_devs[FND_DEV_MAX];
static uint32_t       g_used;

static struct fnd_dev *wrap_alloc(void)
{
    for (uint32_t i = 0; i < FND_DEV_MAX; i++) {
        if (!g_devs[i].used) {
            g_devs[i].used = 1;
            g_devs[i].h    = NULL;
            g_used++;
            return &g_devs[i];
        }
    }
    return NULL;
}

fnd_dev_t fnd_devmgr_get_role(const char *role)
{
    if (role == NULL) return NULL;

    hdf_device_t h = hdf_device_get_role(role);   /* 内部已 +1 引用 */
    if (h == NULL) return NULL;

    struct fnd_dev *d = wrap_alloc();
    if (d == NULL) {
        (void)hdf_device_put(h);                  /* 包装池满：不留悬空引用 */
        return NULL;
    }
    d->h = h;
    return d;
}

const void *fnd_devmgr_get_ops(const char *role, const char *iface_type)
{
    if (role == NULL || iface_type == NULL) return NULL;

    fnd_dev_t d = fnd_devmgr_get_role(role);
    if (d == NULL) return NULL;

    /* ABI 区间放宽为 [1, 0xFFFF]：设备管理器只关心"能用"，具体版本由使用方校验 */
    const void *ops = hdf_service_check(d->h, iface_type, 1, 0xFFFF);
    (void)fnd_devmgr_put(d);
    return ops;
}

int fnd_devmgr_put(fnd_dev_t dev)
{
    if (dev == NULL) return FND_E_INVAL;

    int rc = hdf_device_put(dev->h);
    dev->h    = NULL;
    dev->used = 0;
    if (g_used > 0) g_used--;
    return (rc == HDF_OK) ? FND_OK : FND_E_STATE;
}

int fnd_devmgr_has_role(const char *role)
{
    fnd_dev_t d = fnd_devmgr_get_role(role);
    if (d == NULL) return 0;
    (void)fnd_devmgr_put(d);
    return 1;
}

int fnd_devmgr_require(const char *role, fnd_dev_grade_t grade)
{
    if (fnd_devmgr_has_role(role)) return FND_OK;

    switch (grade) {
    case FND_DEV_REQUIRED: return FND_E_NODEV;    /* 上层必须提供替代路径 */
    case FND_DEV_DEGRADED: return FND_E_UNSUP;    /* 接口一律返回"不支持" */
    case FND_DEV_OPTIONAL: return FND_OK;         /* 静默跳过 */
    default:               return FND_E_INVAL;
    }
}

uint32_t fnd_devmgr_cached(void) { return g_used; }

void fnd_devmgr_reset(void)
{
    osal_crit_key_t k = osal_crit_enter();
    for (uint32_t i = 0; i < FND_DEV_MAX; i++) {
        if (g_devs[i].used && g_devs[i].h != NULL) (void)hdf_device_put(g_devs[i].h);
        g_devs[i].used = 0;
        g_devs[i].h    = NULL;
    }
    g_used = 0;
    osal_crit_exit(k);
}
