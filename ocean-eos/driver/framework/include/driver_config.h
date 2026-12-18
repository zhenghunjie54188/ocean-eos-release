/**
 * @file driver_config.h
 * @brief 板级配置装载的对外契约（framework/core/config）
 * @ingroup group_driver_fw
 */

/*
 * driver_config.h —— 板级配置装载的对外契约（framework/core/config）
 *
 * 对应 OH 的 HCS：形状不同，目的相同 —— 把"板上有哪些设备"变成编译期常量。
 *   OH：  .hcs → hc-gen → .hcb → 运行期解析
 *   本方案：board/targets/ 下的 yaml → gen_board.py → board/gen/board_devices.c（静态表）
 *
 * 差别只有一个：我们**没有解析器**。配置错在生成期报（Python 会指出哪一行），
 * 不在启动期靠一段 C 解析代码去猜 —— 那类代码在 MCU 上既费 flash 又难测。
 *
 * 本模块做的是生成之后的那一道校验：表是生成器产出的，但生成器不认识
 * "两台设备抢同一个路径"这类跨条目约束。
 */

#ifndef DRIVER_CONFIG_H
#define DRIVER_CONFIG_H

#include <stddef.h>          /* NULL / size_t：不用传递包含（check_deps §5） */
#include <stdint.h>

#include "driver_framework.h"   /* 设备描述类型在框架里：配置是框架的一个模块 */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *path;        /* 第一条有问题的设备路径（NULL = 无问题） */
    uint32_t    devices;     /* 表中设备数 */
    uint32_t    errors;      /* 问题条数 */
} hdf_config_report_t;

/*
 * 校验静态设备表。规则：
 *   1. path / driver 非空
 *   2. init_level <= HDF_INIT_MAX
 *   3. 同一张表内 path 不重复（重复会让"按路径查"静默拿到第一个）
 *   4. required 只允许 0/1（写 2 的人以为"更 required"，实际会被当 1，语义要窄）
 * 返回 HDF_OK 或 HDF_E_INVAL；report 可为 NULL。
 */
int hdf_config_validate(const hdf_device_desc_t *devs, uint32_t count,
                        hdf_config_report_t *report);

#ifdef __cplusplus
}
#endif

#endif /* DRIVER_CONFIG_H */
