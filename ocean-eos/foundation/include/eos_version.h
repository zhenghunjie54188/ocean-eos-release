/**
 * @file eos_version.h
 * @brief 版本与 API/ABI 号（单源：仓库根 VERSION，由 CMake 注入 EOS_VERSION_STR）
 * @ingroup group_fnd_core
 */

/*
 * eos_version.h —— 版本与 API/ABI 号（V0.9 / V9-18 / V9-29）
 *
 * 单源：仓库根 `VERSION`（语义化三段，如 0.9.0）。CMake 把它注入为
 * EOS_VERSION_STR；未注入（单编某头/第三方工程自建）时兜底 "0.0.0-dev"，
 * 不冒充正式版本号。
 *
 * 版本号规则（立项 §5.1 / §8.2）：
 *   - EOS_API_VERSION：公共头聚合入口 eos.h 的契约版本（V1.0 = 1）
 *   - FRAMEWORK_API_VERSION：业务框架层 C API 版本（定义在 framework.h，同处只做存在性断言）
 *   - HDI：driver/hdi/include/version.h（HDF_HDI_VERSION_* / HDF_ABI_*）唯一真值
 *   - 只增不改：V1.0 起破坏性改动升 MAJOR；废弃走 alias + 至少保留一个大版本
 */

#ifndef EOS_VERSION_H
#define EOS_VERSION_H

#include <stdint.h>

/* 固件版本串（不含前缀 V），如 "0.9.0" */
#ifndef EOS_VERSION_STR
#define EOS_VERSION_STR "0.0.0-dev"
#endif

/* 公共 API 契约版本（冻结清单见 docs/output/standards/07-接口冻结清单.md） */
#define EOS_API_VERSION 1

/* 冻结清单与兼容门禁的机读基线标记（check_api_freeze.py 用；变更需人工评审） */
#define EOS_API_FROZEN_AT "V1.0"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 返回固件版本字符串（单源 VERSION，如 "0.9.0"，不含前缀 V）。
 *  @pre  无
 *  @post 返回静态常量字符串（程序生命周期内有效，不释放）
 *  @isr  允许（只读常量）
 *  上下文：任意 */
const char *eos_version(void);

/** @brief 返回公共 API 契约版本（EOS_API_VERSION）。
 *  @pre  无
 *  @post 返回正整数常量（当前 1）
 *  @isr  允许（只读常量）
 *  上下文：任意 */
uint32_t eos_api_version(void);

#ifdef __cplusplus
}
#endif

#endif /* EOS_VERSION_H */
