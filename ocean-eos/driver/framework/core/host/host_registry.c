/*
 * host_registry.c —— 逻辑 Host 注册表（framework/core/host）
 *
 * 默认 host：不经 hdf_host_register() 直接登记的设备（单测、兼容路径）落在这里。
 * 语义上是 PUBLIC —— 否则所有老用例的 find_first 会一夜之间查不到设备。
 *
 * 注册是数据面，probe 顺序是控制面：顺序调度在 host/devmgr.c，
 * 分开的理由很实际 —— 改顺序时不该担心碰到注册逻辑（V0.4 W3 的教训）。
 */

#include <string.h>

#include "hdf_internal.h"

static const hdf_host_t *g_hosts[HDF_MAX_HOSTS];
static uint32_t          g_host_count;

static const hdf_host_t g_default_host = {
    .name             = "host.default",
    .controller_class = NULL,
    .devices          = NULL,
    .device_count     = 0u,
    .policy           = HDF_POLICY_PUBLIC,
};

int hdf_host_register(const hdf_host_t *host)
{
    if (host == NULL || host->name == NULL) return HDF_E_INVAL;
    if (host->policy != HDF_POLICY_NONE && host->policy != HDF_POLICY_PUBLIC)
        return HDF_E_INVAL;
    if (host->device_count > 0u && host->devices == NULL) return HDF_E_INVAL;
    if (g_host_count >= HDF_MAX_HOSTS) return HDF_E_NOMEM;

    for (uint32_t i = 0; i < g_host_count; i++) {
        if (g_hosts[i]->name != NULL && strcmp(g_hosts[i]->name, host->name) == 0)
            return HDF_E_STATE;
    }

    /* 先把设备全部登记进去；任何一个失败就整体回滚。
       不回滚的话会出现"host 登记了但设备少了一半"，而少的那半个不会报错，
       只会在启动后表现为某个角色查不到——比直接失败难查得多。 */
    uint32_t before = hdf_desc_slot_count();
    for (uint32_t i = 0; i < host->device_count; i++) {
        int rc = hdf_desc_add(&host->devices[i], host);
        if (rc != HDF_OK) {
            hdf_desc_truncate(before);
            return rc;
        }
    }

    g_hosts[g_host_count++] = host;
    return HDF_OK;
}

uint32_t hdf_host_count(void) { return g_host_count; }

const hdf_host_t *hdf_host_at(uint32_t idx)
{
    return (idx < g_host_count) ? g_hosts[idx] : NULL;
}

const hdf_host_t *hdf_default_host(void) { return &g_default_host; }

void hdf_host_registry_reset(void) { g_host_count = 0u; }
