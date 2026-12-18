/*
 * driver_registry.c —— 驱动注册表（framework/core/driver）
 *
 * 为什么用注册表而不是纯链接段（架构 02 §2.3 的回写版）：
 *   段收集要求链接脚本里有 KEEP(*(.hdf_drivers))，且 __start_/__stop_ 符号
 *   在 PE/COFF 与部分工具链下不可靠。注册表在两头都成立，还能被单测直接清空重来。
 *
 * V0.5：从单文件 registry.c 拆出的三块之一。拆分不是洁癖 —— 注册表原来同时
 * 管驱动、设备描述、Host 与 probe，任何一处改动都要把 354 行读完才能确认
 * "有没有碰到别的表"。现在一张表一个文件，probe 在 host/devmgr.c。
 */

#include <string.h>

#include "hdf_internal.h"

static const hdf_driver_entry_t *g_drivers[HDF_MAX_DRIVERS];
static uint32_t                  g_driver_count;

int hdf_driver_register(const hdf_driver_entry_t *entry)
{
    if (entry == NULL || entry->name == NULL) return HDF_E_INVAL;
    if (entry->bind == NULL) return HDF_E_INVAL;     /* 没有 bind 无法解析配置 */

    /* 重名直接视为错误：两个驱动抢同一个名字，后果是设备静默用错驱动 */
    for (uint32_t i = 0; i < g_driver_count; i++) {
        if (g_drivers[i]->name != NULL && strcmp(g_drivers[i]->name, entry->name) == 0)
            return HDF_E_STATE;
    }
    if (g_driver_count >= HDF_MAX_DRIVERS) return HDF_E_NOMEM;

    g_drivers[g_driver_count++] = entry;
    return HDF_OK;
}

const hdf_driver_entry_t *hdf_driver_find(const char *name)
{
    if (name == NULL) return NULL;
    for (uint32_t i = 0; i < g_driver_count; i++) {
        if (g_drivers[i]->name != NULL && strcmp(g_drivers[i]->name, name) == 0)
            return g_drivers[i];
    }
    return NULL;
}

uint32_t hdf_driver_count(void) { return g_driver_count; }

void hdf_driver_registry_reset(void) { g_driver_count = 0u; }
