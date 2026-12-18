/*
 * hdf_bus.c —— 统一总线对象（V0.2 新增，D-V2-7）
 *
 * 只做四件事，别的一概不做：
 *   1. 对象池：静态 8 槽，零 malloc（H2）
 *   2. 互斥：总线事务必须串行，锁放在这里，各 core 不再各造一把
 *   3. 统计：xfer_cnt / err_cnt，现场判断"线材/上拉/时序"问题靠它
 *   4. LL 绑定表：一种 kind 一份，hdf_mcu_init 一次绑完
 *
 * 不做的：事务重试、参数校验、错误映射 —— 那些是业务语义，留在各 *_core.c。
 * 这条界线如果模糊，hdf_bus 就会变成"什么都管的上帝对象"。
 */

#include <string.h>

#include "hdf_internal.h"

#define HDF_LL_MAX 8

typedef struct {
    const char *kind;
    const void *ll;
    void       *hw;
} ll_slot_t;

static hdf_bus_t g_bus[HDF_BUS_MAX];
static ll_slot_t g_ll[HDF_LL_MAX];

/* ─────────────────────────── 对象池 ─────────────────────────── */

void hdf_bus_reset(void)
{
    memset(g_bus, 0, sizeof(g_bus));
    memset(g_ll, 0, sizeof(g_ll));
}

hdf_bus_t *hdf_bus_alloc(const char *name, const char *kind, uint32_t speed)
{
    if (kind == NULL) return NULL;

    for (uint32_t i = 0; i < HDF_BUS_MAX; i++) {
        if (g_bus[i].used) continue;

        hdf_bus_t *bus = &g_bus[i];
        memset(bus, 0, sizeof(*bus));
        bus->name  = name;
        bus->kind  = kind;
        bus->speed = speed;

        if (drv_mutex_create_static(&bus->lock, kind, bus->lock_mem) != 0)
            return NULL;

        bus->used = 1;
        return bus;
    }
    return NULL;
}

void hdf_bus_free(hdf_bus_t *bus)
{
    if (bus == NULL || !bus->used) return;
    (void)drv_mutex_delete(bus->lock);
    bus->ll   = NULL;
    bus->hw   = NULL;
    bus->used = 0;
}

int hdf_bus_bind_ll(hdf_bus_t *bus, const void *ll, void *hw)
{
    if (bus == NULL || !bus->used || ll == NULL) return HDF_E_INVAL;
    if (bus->ll != NULL && bus->ll != ll) return HDF_E_STATE;   /* 重复绑定 */
    bus->ll = ll;
    bus->hw = hw;
    return HDF_OK;
}

/* ─────────────────────────── LL 绑定表 ─────────────────────────── */

int hdf_ll_bind(const char *kind, const void *ll, void *hw)
{
    if (kind == NULL || ll == NULL) return HDF_E_INVAL;

    for (uint32_t i = 0; i < HDF_LL_MAX; i++) {
        if (g_ll[i].kind == NULL) {
            g_ll[i].kind = kind;
            g_ll[i].ll   = ll;
            g_ll[i].hw   = hw;
            return HDF_OK;
        }
        if (strcmp(g_ll[i].kind, kind) == 0) {   /* 覆盖：允许同 kind 重新绑定 */
            g_ll[i].ll = ll;
            g_ll[i].hw = hw;
            return HDF_OK;
        }
    }
    return HDF_E_NOMEM;
}

const void *hdf_ll_get(const char *kind, void **hw_out)
{
    if (kind == NULL) return NULL;
    for (uint32_t i = 0; i < HDF_LL_MAX; i++) {
        if (g_ll[i].kind != NULL && strcmp(g_ll[i].kind, kind) == 0) {
            if (hw_out != NULL) *hw_out = g_ll[i].hw;
            return g_ll[i].ll;
        }
    }
    return NULL;
}

/* ─────────────────────────── 锁与统计 ─────────────────────────── */

int hdf_bus_lock(hdf_bus_t *bus, uint32_t timeout_us)
{
    if (bus == NULL || !bus->used) return HDF_E_INVAL;
    return (drv_mutex_lock(bus->lock, timeout_us) == 0) ? HDF_OK : HDF_E_BUSY;
}

int hdf_bus_unlock(hdf_bus_t *bus)
{
    if (bus == NULL || !bus->used) return HDF_E_INVAL;
    return (drv_mutex_unlock(bus->lock) == 0) ? HDF_OK : HDF_E_STATE;
}

void hdf_bus_on_xfer(hdf_bus_t *bus, int rc)
{
    if (bus == NULL || !bus->used) return;
    bus->xfer_cnt++;
    if (rc != HDF_OK) bus->err_cnt++;
}

uint32_t hdf_bus_caps(const hdf_bus_t *bus)
{
    return (bus != NULL && bus->used) ? bus->caps : 0u;
}

void hdf_bus_set_caps(hdf_bus_t *bus, uint32_t caps)
{
    if (bus != NULL && bus->used) bus->caps = caps;
}
