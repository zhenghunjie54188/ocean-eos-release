/**
 * @file framework.h
 * @brief 业务框架层聚合头 + C API 版本
 * @ingroup group_framework
 */

/*
 * framework.h —— 业务框架层聚合头 + C API 版本
 *
 * 对外只暴露 C99 标准 API：不透明句柄 + 统一返回码 + 静态内存 + extern "C"。
 * 版本只增不改：FRAMEWORK_API_VERSION 变更时才允许破坏性调整。
 */

#ifndef FRAMEWORK_H
#define FRAMEWORK_H

#include <stdint.h>
#include <stddef.h>

#define FRAMEWORK_API_VERSION 1

#include "ability.h"
#include "app.h"
#include "want.h"
#include "launcher.h"
#include "svc.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 返回框架 API 版本字符串。
 * @pre  无
 * @post 返回静态字符串（不释放）
 * @isr  允许（只读常量）
 * 上下文：任意 */
const char *framework_version(void);

/** 聚合诊断：App 数 / Want 路由数 / 队列深度 / svc 缓存数 / Ability 数。
 * @pre  buf 非 NULL 且 cap > 0
 * @post 成功写入以 0 结尾的一行文本并返回字节数（不含 0）；cap 不足返回 0
 * @isr  禁止
 * 上下文：任务上下文 */
uint32_t framework_dump(char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* FRAMEWORK_H */
