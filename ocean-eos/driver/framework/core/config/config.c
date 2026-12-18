/*
 * config.c —— 板级静态表的校验（framework/core/config）
 *
 * 为什么这层存在：生成器（tools/gen_board.py）只保证"YAML 语法对、字段齐"，
 * 它不知道"两台设备抢同一个 /dev 路径"。这类跨条目约束如果不在编译后校验一次，
 * 表现是启动后按路径查设备静默拿到第一个 —— 最难查的一类。
 *
 * 只读、不分配、不改表：校验器不该有副作用，否则它就不能在任意时刻跑。
 */

#include <string.h>

#include "driver_config.h"

static int path_dup(const hdf_device_desc_t *devs, uint32_t idx)
{
    for (uint32_t i = 0; i < idx; i++) {
        if (devs[i].path != NULL && strcmp(devs[i].path, devs[idx].path) == 0) return 1;
    }
    return 0;
}

int hdf_config_validate(const hdf_device_desc_t *devs, uint32_t count,
                        hdf_config_report_t *report)
{
    hdf_config_report_t r = { NULL, 0u, 0u };

    if (devs == NULL || count == 0u) {
        if (report != NULL) *report = r;
        return HDF_E_INVAL;
    }

    r.devices = count;

    for (uint32_t i = 0; i < count; i++) {
        int bad = 0;

        if (devs[i].path == NULL || devs[i].path[0] == '\0') bad = 1;
        if (devs[i].driver == NULL || devs[i].driver[0] == '\0') bad = 1;
        if (devs[i].init_level > HDF_INIT_MAX) bad = 1;
        if (devs[i].required > 1u) bad = 1;
        if (!bad && path_dup(devs, i)) bad = 1;

        if (bad) {
            if (r.errors == 0u) r.path = devs[i].path;
            r.errors++;
        }
    }

    if (report != NULL) *report = r;
    return (r.errors == 0u) ? HDF_OK : HDF_E_INVAL;
}
