/**
 * @file hdf.h
 * @brief 驱动子系统兼容伞头（V0.5 起）
 * @ingroup group_driver_fw
 */

/*
 * hdf.h —— 驱动子系统兼容伞头（V0.5 起）
 *
 * 真正的定义已经拆到：
 *   hdi/include/hdf_types.h        错误码 / 初始化档位 / 引脚 / 日志
 *   hdi/include/<class>_if.h       每类外设的服务契约
 *   framework/include/driver_framework.h  设备模型 / 生命周期 / 查找 / Host
 *   pal/include/driver_pal.h       芯片抽象契约
 *
 * 保留本文件的目的：二十多个用例、组件与 app 都写的是 `#include "hdf.h"`，
 * 目录重排不该制造一次无收益的大 diff（提案 §8 R1）。新代码请直接 include
 * 需要的那个头 —— 让编译期就能看出"你到底依赖哪一层"。
 */

#ifndef HDF_H
#define HDF_H

#include "driver_framework.h"

#endif /* HDF_H */
