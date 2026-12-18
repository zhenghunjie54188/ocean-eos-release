/**
 * @file fnd_ext.h
 * @brief 组件实现、服务层调用的扩展点（依赖倒置）
 * @ingroup group_fnd_svc
 */

/*
 * fnd_ext.h —— 组件实现、服务层调用的扩展点（依赖倒置）
 *
 * 为什么单独成头：
 *   系统服务层有两类对外接口，方向相反，混在一起会让人误判分层：
 *
 *     1. **服务接口**（fnd_net.h / fnd_config.h …）
 *        服务层提供，上层调用。方向：上 → 下。组件**不该**引它们，
 *        要用服务就 samgr_get()。
 *
 *     2. **扩展点**（本文件）
 *        服务层**定义**，下层**实现**。方向：下 → 上，但这是依赖倒置，
 *        不是越层——组件提供能力，服务层在切面处调用它。
 *
 *   之前这两类都写在 fnd_net.h / fnd_config.h 里，于是组件为了注册一个
 *   backend，不得不 include 整个服务头（连带看到 fnd_net_ready、fnd_config_get
 *   等它不该用的东西）。check_deps 把这判成反向依赖，是对的。
 *
 * 使用方：components/communication/net、components/storage/kv
 * 提供方：foundation/src/net_abst.c、foundation/src/config.c
 */

#ifndef FND_EXT_H
#define FND_EXT_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"   /* 接口约定返回 FND_OK / 负值，不能靠调用方传递包含 */

#ifdef __cplusplus
extern "C" {
#endif

/* ============================ net 后端扩展点 ============================ */

typedef int fnd_sock_t;
#define FND_SOCK_INVALID  (-1)
/* 后端实现需要的错误码与常量 —— 与 backend_t 同属一份契约，
 * 之前只有回调结构迁了过来，常量还留在 fnd_net.h，net_lwip 一用就断链。 */
#define FND_NET_E_ARG      (-1)
#define FND_NET_E_NOINIT   (-2)   /* 没有注册后端 */
#define FND_NET_E_IO       (-3)
#define FND_NET_E_TIMEOUT  (-4)
#define FND_NET_E_CLOSED   (-5)
#define FND_NET_E_NOMEM    (-6)
#define FND_NET_E_ADDR     (-7)   /* 地址非法/不可达 */

#define FND_NET_WAIT_FOREVER  0xFFFFFFFFu

#define FND_NET_AF_INET   2
#define FND_SOCK_STREAM   1
#define FND_SOCK_DGRAM    2

/* 构造网络序 IPv4 地址（纯函数，无状态） */
uint32_t fnd_net_ip4(uint8_t a, uint8_t b, uint8_t c, uint8_t d);


typedef struct {
    int (*socket)(int type);
    int (*connect)(int s, uint32_t ip_be, uint16_t port, uint32_t timeout_ms);
    int (*bind)(int s, uint32_t ip_be, uint16_t port);
    int (*listen)(int s, int backlog);
    int (*accept)(int s, uint32_t timeout_ms);
    int (*send)(int s, const void *buf, size_t len, uint32_t timeout_ms);
    int (*recv)(int s, void *buf, size_t len, uint32_t timeout_ms);
    int (*close)(int s);
} fnd_net_backend_t;

/* 注册后端（只保留最近一次注册的那份）。
 * @pre  be 指向静态生命周期结构；成员至少填 socket/connect/send/recv/close
 * @post 后端可用，fnd_net_ready() 返回 1
 * @isr  禁止 */
int fnd_net_backend_register(const fnd_net_backend_t *be);

/* ============================ config 持久化扩展点 ============================ */

/* 读回：成功返回 0 并写入 buf；无此项或失败返回非 0 */
typedef int (*fnd_config_persist_get_fn)(const char *key, char *buf, size_t len);
/* 落盘：成功返回 0 */
typedef int (*fnd_config_persist_set_fn)(const char *key, const char *val);

/* 注入/解除（NULL,NULL 解除）。传 NULL 后配置退化为纯内存表。
 * 回调在**临界区之外**被调用：Flash 擦写是毫秒级，绝不能关中断去做。 */
void fnd_config_set_persist(fnd_config_persist_get_fn get, fnd_config_persist_set_fn set);

/* 当前是否已接持久层（诊断/单测用） */
int fnd_config_has_persist(void);

#ifdef __cplusplus
}
#endif

#endif /* FND_EXT_H */
