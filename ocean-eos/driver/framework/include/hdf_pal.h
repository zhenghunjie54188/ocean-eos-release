/**
 * @file hdf_pal.h
 * @brief 兼容别名（V0.5 起）：芯片抽象契约已移入 pal/include/driver_pal.h
 * @ingroup group_driver_fw
 */

/*
 * hdf_pal.h —— 兼容别名（V0.5 起）：芯片抽象契约已移入 pal/include/driver_pal.h
 *
 * 为什么还留一份：controller/<soc>/ 下的 *_ll.c 与 hdf_internal.h 都 include "hdf_pal.h"，
 * 保留别名可以让"移动文件"与"改 20 处 include 字面量"这两件事解耦（R1）。
 * 新代码直接 include "driver_pal.h"。
 */

#ifndef HDF_PAL_H
#define HDF_PAL_H

#include "driver_pal.h"

#endif /* HDF_PAL_H */
