/**
 * @file hdf_system_if.h
 * @brief 驱动子系统的「装配期契约」
 * @ingroup group_hdf_core
 */

/*
 * hdf_system_if.h —— 驱动子系统的「装配期契约」
 *
 * 为什么 HDI 需要这一份：
 *   `*_if.h` 是**运行期服务契约**（设备已经就绪，调 ops 干活）。
 *   但上层还需要另一类能力：初始化整个驱动子系统、统计枚举到多少设备、
 *   按角色取设备句柄 —— 这些发生在设备就绪**之前**或**之外**，不属于任何
 *   单个外设类的服务契约。
 *
 *   V0.6 把这些函数放在 driver/framework/include/driver_framework.h 里，
 *   于是 foundation 为了调一个 hdf_init()，不得不 include 整个框架头
 *   （里面有 host 注册、设备树、policy —— 全是装配内部结构）。
 *   实测：foundation 只用到 3 个符号，却引了整个框架头。
 *
 * 现在的边界：
 *   hdi/include/xxx_if.h        ← 运行期服务（ops 表）
 *   hdi/include/hdf_system_if.h ← 装配期（本文件）
 *   framework/include/          ← 层内实现细节，不再对外
 *
 * 注：上面写 xxx_if.h 而不是通配形式 —— 通配里的斜杠加星号会在注释内再开一个
 * 注释起点，GCC 报 -Wcomment、Doxygen 直接 "end of file inside a nested comment"
 * 并中止（WARN_AS_ERROR=YES 下等于门禁失败）。这是 2026-12-13 实际踩到的一次。
 */

#ifndef HDF_SYSTEM_IF_H
#define HDF_SYSTEM_IF_H

#include <stdint.h>
#include <stddef.h>

#include "hdf_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化驱动子系统：按 host 的 init_level 由外层到内层依次 probe。
 * @pre  板级 yaml 已生成、设备描述已静态注册
 * @post 设备表已填充，就绪设备可被 hdf_device_get_role 取到
 * @isr  禁止（内部会调 OS 原语） */
int hdf_init(void);

/* 反初始化：释放设备引用、清空注册表。仅用于关机与单测。
 * @pre  hdf_init 已成功
 * @post 注册表为空
 * @isr  禁止 */
void hdf_deinit(void);

/* 已枚举设备数（诊断用，启动日志的 `设备 N` 出自这里）。
 * @pre  无
 * @post 返回当前注册的设备数
 * @isr  允许（只读计数） */
uint32_t hdf_device_count(void);

/* 按角色取设备句柄（推荐方式，角色在 board yaml 中定义）。
 * @pre  role 非空，且 yaml 里有对应角色
 * @post 成功返回句柄并 +1 引用，用完必须 hdf_device_put；
 *       失败返回 NULL（required=0 的设备缺失是正常情况）
 * @isr  禁止（涉及引用计数与临界区） */
hdf_device_t hdf_device_get_role(const char *role);

#ifdef __cplusplus
}
#endif

#endif /* HDF_SYSTEM_IF_H */
