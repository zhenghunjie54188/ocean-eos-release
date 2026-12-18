/*
 * device_registry.c —— 设备描述与设备对象池（framework/core/device）
 *
 * 两个东西放一个文件，因为它们同寿：描述槽（谁登记了什么）与对象池
 * （probe 之后的对象）一一对应，hdf_registry_reset 必须同时清掉。
 * 分开放反而要导出两倍的内部访问器。
 *
 * 描述槽里存的是"描述 + 归属 host"：设备归谁是**注册信息**，
 * 不是启动期的临时判断（V0.4 W3 的教训）。
 */

#include <string.h>

#include "hdf_internal.h"

typedef struct {
    const hdf_device_desc_t *desc;
    const hdf_host_t        *host;
} hdf_desc_slot_t;

static hdf_desc_slot_t g_descs[HDF_MAX_DEVICES];
static uint32_t        g_desc_count;

/* 设备对象池：静态，运行期零 malloc（H2） */
static struct hdf_device g_dev_pool[HDF_MAX_DEVICES];
static uint8_t           g_dev_used[HDF_MAX_DEVICES];

/* ─────────── 描述槽 ─────────── */

int hdf_desc_add(const hdf_device_desc_t *desc, const hdf_host_t *host)
{
    if (desc == NULL || desc->path == NULL || desc->driver == NULL) return HDF_E_INVAL;
    if (desc->init_level > HDF_INIT_MAX) return HDF_E_INVAL;
    if (g_desc_count >= HDF_MAX_DEVICES) return HDF_E_NOMEM;

    g_descs[g_desc_count].desc = desc;
    g_descs[g_desc_count].host = host;
    g_desc_count++;
    return HDF_OK;
}

int hdf_device_register(const hdf_device_desc_t *desc)
{
    return hdf_desc_add(desc, hdf_default_host());
}

uint32_t hdf_desc_slot_count(void) { return g_desc_count; }

const hdf_device_desc_t *hdf_desc_slot_get(uint32_t idx, const hdf_host_t **host_out)
{
    if (idx >= g_desc_count) {
        if (host_out != NULL) *host_out = NULL;
        return NULL;
    }
    if (host_out != NULL) *host_out = g_descs[idx].host;
    return g_descs[idx].desc;
}

const hdf_host_t *hdf_desc_host_of(const hdf_device_desc_t *desc)
{
    if (desc == NULL) return hdf_default_host();
    for (uint32_t i = 0; i < g_desc_count; i++) {
        if (g_descs[i].desc == desc) return g_descs[i].host;
    }
    return hdf_default_host();      /* 未登记的临时描述（单测直接 probe） */
}

void hdf_desc_truncate(uint32_t count)
{
    if (count >= g_desc_count) return;
    for (uint32_t i = count; i < g_desc_count; i++) {
        g_descs[i].desc = NULL;
        g_descs[i].host = NULL;
    }
    g_desc_count = count;
}

uint32_t hdf_device_count(void) { return g_desc_count; }

void hdf_desc_registry_reset(void)
{
    g_desc_count = 0u;
    (void)memset(g_descs, 0, sizeof(g_descs));
}

/* ─────────── 设备对象池 ─────────── */

struct hdf_device *hdf_device_alloc(const hdf_device_desc_t *desc)
{
    for (uint32_t i = 0; i < HDF_MAX_DEVICES; i++) {
        if (!g_dev_used[i]) {
            struct hdf_device *d = &g_dev_pool[i];
            g_dev_used[i] = 1;
            d->desc         = desc;
            d->driver       = NULL;
            d->service_ops  = NULL;
            d->service_type = NULL;
            d->service_abi  = 0;
            d->priv         = NULL;
            d->ref_count    = 0;
            d->state        = HDF_DEV_UNUSED;
            d->host         = NULL;
            d->published    = 0;
            return d;
        }
    }
    return NULL;
}

void hdf_device_free(struct hdf_device *dev)
{
    if (dev == NULL) return;
    for (uint32_t i = 0; i < HDF_MAX_DEVICES; i++) {
        if (&g_dev_pool[i] == dev) {
            g_dev_used[i] = 0;
            dev->desc = NULL;
            dev->state = HDF_DEV_UNUSED;
            return;
        }
    }
}

/* ─── 槽位遍历（manager/device_tree.c 用）─── */

struct hdf_device *hdf_device_pool_first(void)
{
    return &g_dev_pool[0];
}

struct hdf_device *hdf_device_pool_index(uint32_t idx)
{
    return (idx < HDF_MAX_DEVICES) ? &g_dev_pool[idx] : NULL;
}

struct hdf_device *hdf_device_pool_next(struct hdf_device *cur)
{
    if (cur == NULL) return NULL;
    for (uint32_t i = 0; i < HDF_MAX_DEVICES; i++) {
        if (&g_dev_pool[i] == cur)
            return (i + 1u < HDF_MAX_DEVICES) ? &g_dev_pool[i + 1u] : NULL;
    }
    return NULL;
}

uint8_t hdf_device_is_used(const struct hdf_device *d)
{
    if (d == NULL) return 0;
    for (uint32_t i = 0; i < HDF_MAX_DEVICES; i++) {
        if (&g_dev_pool[i] == d) return g_dev_used[i];
    }
    return 0;
}

void hdf_device_pool_reset(void)
{
    (void)memset(g_dev_pool, 0, sizeof(g_dev_pool));
    (void)memset(g_dev_used, 0, sizeof(g_dev_used));
}
