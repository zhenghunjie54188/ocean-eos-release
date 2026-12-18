/**
 * @file eos.h
 * @brief 公共 API 单一聚合入口（版本/ABI 查询 + 常用公共头一次引入；V0.9 / V9-29）
 * @ingroup group_framework
 */

/*
 * eos.h —— 公共 API 单一聚合入口（V1.0 面向使用者的门面，立项 §8.2）
 *
 * 定位：
 *   - 「一个 include 拿到全部对外公共头」：版本/ABI（eos_version.h）、错误码、启动胶水、
 *     生命周期、服务总线（samgr）、业务框架层（framework.h 的 ability/app/want/launcher/svc）。
 *   - **不隐藏**各模块头：仍可单独 `#include "framework.h"` / `"samgr.h"` / …（只增不改）。
 *   - 不包含组件头（log/kv/fs/… 随裁剪变化）与驱动/HDI 头（应用层 R3 不得直接碰）：
 *     组件能力经服务总线或封装接口获得，不把可选件拖进聚合入口。
 *
 * 启动约定（eos_init 约定，V1.0）：
 *   本模块**不提供**隐式全局初始化的 `eos_init()` —— 初始化顺序显式登记在
 *   `fnd_lifecycle_register()`（EARLY → SERVICE → DEVICE → ABILITY → READY），
 *   由 `fnd_lifecycle_run_all()` 执行；`apps/demo/app_main.c` 是标准样板。
 *   应用只需在入口处用 `eos_check_api(EOS_API_VERSION)` 验一次 ABI 是否配对。
 *
 * 版本宏（单源，见 docs/output/standards/07-接口冻结清单.md）：
 *   EOS_VERSION_STR（仓库根 VERSION） · EOS_API_VERSION（本入口契约 = 1）
 *   FRAMEWORK_API_VERSION（业务框架层 = 1） · HDF_HDI_VERSION_* / HDF_ABI_*（HDI 唯一真值）
 */

#ifndef EOS_H
#define EOS_H

#include <stdint.h>

#include "eos_version.h"       /* EOS_VERSION_STR / EOS_API_VERSION / eos_version() / eos_api_version() */
#include "fnd_err.h"           /* FND_OK / FND_E_*（Foundation 码段 -200..-299） */
#include "fnd_boot.h"          /* 启动胶水：hdf_init / 阶段编排 / 栈水位 */
#include "fnd_lifecycle.h"     /* 启动顺序显式登记 */
#include "samgr.h"             /* 服务总线：samgr_register / samgr_get / samgr_run_stage */
#include "framework.h"         /* 业务框架层聚合：ability/app/want/launcher/svc */

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 聚合入口 API/ABI 版本自检（应用入口可选调用一次；纯比较无副作用）。
 *  @pre  expect_api 为调用方期望的 EOS_API_VERSION（通常直接传 EOS_API_VERSION 宏）
 *  @post 相等返回 FND_OK(0)；不等返回 FND_E_INVAL(-200)；不改任何全局状态
 *  @isr  允许（纯比较，不阻塞、不分配）
 *  上下文：任意 */
int eos_check_api(uint32_t expect_api);

#ifdef __cplusplus
}
#endif

#endif /* EOS_H */
