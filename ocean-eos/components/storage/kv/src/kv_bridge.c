/*
 * kv_bridge.c —— kv 作为 fnd_config 的持久化后端（V0.1 T3 / P6 / P11）
 *
 * 依赖方向（必须守住，R2 规则会编译期拦住反例）：
 *       components/kv  ──include──▶  foundation/fnd_config.h
 *       foundation     ──X───────▶  components/kv
 *
 * 所以这里不是"config 去调 kv"，而是"kv 把自己塞进 config 的两个函数指针"。
 * 好处：裁掉 kv 组件时 Foundation 一行都不用改，自动退化为内存表。
 *
 * 值编码（"u:123" / "s:xxx"）由 Foundation 负责，本文件只做透明搬运——
 * kv 是弱类型库，不该知道业务字段是数字还是字符串。
 */

#include <stddef.h>
#include <stdint.h>

#include "fnd_ext.h"    /* 扩展点：config 持久化注册（不引 fnd_config.h）*/
#include "kv.h"

static int kv_cfg_get(const char *key, char *buf, size_t len)
{
    if (key == NULL || buf == NULL || len == 0) return -1;
    return (kv_get_str(key, buf, len) == KV_OK) ? 0 : -1;
}

static int kv_cfg_set(const char *key, const char *val)
{
    if (key == NULL || val == NULL) return -1;
    return (kv_set_str(key, val) == KV_OK) ? 0 : -1;
}

int kv_bind_config(void)
{
    fnd_config_set_persist(kv_cfg_get, kv_cfg_set);
    return fnd_config_has_persist() ? KV_OK : -1;
}
