/**
 * @file fnd_devmgr.h
 * @brief 设备管理器：按角色取设备（04 §4.2.3）
 * @ingroup group_fnd_hw
 */

/*
 * fnd_devmgr.h —— 设备管理器：按角色取设备（04 §4.2.3）
 *
 * 这是"包装"的核心：上层不说设备路径，说角色。
 *   换传感器从 SHT30 换成 SHT40，只改 board.yaml 的 driver 字段，组件代码不动。
 *
 * 角色命名规范 <域>.<用途>：sensor.temp_main / storage.main / display.primary。
 * 角色是契约，写进架构文档后不许随意改名。
 */

#ifndef FND_DEVMGR_H
#define FND_DEVMGR_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 说明：这里刻意不暴露 hdf_device_t（应用层不得 include hdf/），
   用不透明句柄代替。拿到句柄后只能通过 fnd_devmgr_* 系列使用。 */
typedef struct fnd_dev *fnd_dev_t;

/*
 * 降级级别（09 §3.1）：
 *   REQUIRED  没有就失败，上层必须提供替代路径（如存储）
 *   DEGRADED  没有就进降级模式，接口返回 FND_E_UNSUP（如显示）
 *   OPTIONAL  没有就静默跳过（如调试串口）
 */
typedef enum {
    FND_DEV_REQUIRED = 0,
    FND_DEV_DEGRADED = 1,
    FND_DEV_OPTIONAL = 2
} fnd_dev_grade_t;

/** @brief 按角色取设备句柄（+1 引用，用完 fnd_devmgr_put） */
fnd_dev_t fnd_devmgr_get_role(const char *role);

/** @brief 按角色取接口指针；类型不符返回 NULL */
const void *fnd_devmgr_get_ops(const char *role, const char *iface_type);

/** @brief 归还引用 */
int fnd_devmgr_put(fnd_dev_t dev);

/** @brief 设备是否存在（用于降级判定，不产生引用） */
int fnd_devmgr_has_role(const char *role);

/** @brief 按降级级别检查角色，把"缺设备"变成明确的返回值而不是分支散落各处 */
int fnd_devmgr_require(const char *role, fnd_dev_grade_t grade);

/** @brief 已缓存的角色数（容量 8） */
uint32_t fnd_devmgr_cached(void);

/** @brief 清空缓存（仅单测用） */
void fnd_devmgr_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_DEVMGR_H */
