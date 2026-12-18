/**
 * @file samgr.h
 * @brief 服务管理器（System Ability Manager）
 * @ingroup group_fnd_core
 */

/*
 * samgr.h —— 服务管理器（System Ability Manager）
 *
 * 定位：系统服务层唯一的中枢。它回答两个问题——
 *   ① 谁存在？（注册 / 查找 / 按能力找）
 *   ② 谁该起来了？（启动阶段 / 依赖顺序 / 生命周期 / 状态通知）
 *
 * 边界（与 IPC 的分工，不要合并）：
 *   samgr  知道"谁存在"，但**不传输任何数据**
 *   ipc    知道"怎么调用、怎么传参"，但**不知道谁存在**
 *   （曾设想"跨节点时 samgr_get 返回本地代理、代理内部调 ipc_call"。
 *    实际落地的 dist 是独立子系统：调用方直接拿 dist 的 ops 发帧，
 *    不经 samgr 代理。这条设想目前没有实现，不要照着它写代码。）
 *
 * 与 V0.6 的 fnd_service 的关系：
 *   fnd_service 是这套东西的雏形（128 行，字符串双键，无状态）。
 *   V0.7 把实现换成 SAMGR；兼容层（fnd_service.h + service_bus.c）已于 2026-12-12
 *   下架，调用点全部改成 samgr_* 直调。
 *   两条查找路径并存：ID（主）与 name+type（兼容）。后者留给"只知道名字"的
 *   取用点（如按角色名查服务），删不删取决于这类调用是否还活着。
 *
 * 不做（见立项书 §10）：
 *   动态加载/卸载、跨进程代理、profile 条件匹配、uid/gid 权限。
 */

#ifndef SAMGR_H
#define SAMGR_H

#include <stdint.h>
#include <stddef.h>

#include "fnd_err.h"
#include "samgr_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint16_t samgr_id_t;

/* 服务生命周期。REGISTERED 与 READY 的区别就是"注册了但还没 start"。 */
typedef enum {
    SAMGR_NONE = 0,
    SAMGR_REGISTERED,   /* 已登记，未启动 */
    SAMGR_STARTING,     /* on_start 执行中 */
    SAMGR_READY,        /* 可用，取句柄能拿到 */
    SAMGR_BUSY,         /* 可用但正忙（可选态，由服务自己置） */
    SAMGR_STOPPED,      /* 已停止，资源已释放 */
    SAMGR_FAULT         /* on_start 失败或运行期故障；restart 可救 */
} samgr_state_t;

/* 启动阶段。沿用 V0.6 的 fnd_lifecycle 五级，收敛为四段（ABILITY 与 READY 合并）。 */
typedef enum {
    SAMGR_STAGE_EARLY = 0,   /* 板级、时钟、串口 */
    SAMGR_STAGE_SERVICE,     /* 核心服务：samgr / log / config */
    SAMGR_STAGE_DEVICE,      /* 依赖设备就绪：devmgr / fs / net */
    SAMGR_STAGE_READY        /* 业务服务：sensor / ota / dist */
} samgr_stage_t;

/* 启动策略 */
#define SA_F_AUTO        (1u << 0)   /* 到阶段就自动 start */
#define SA_F_ONDEMAND    (1u << 1)   /* 只注册，首次 samgr_get 时懒启动 */

typedef struct {
    int (*on_start)(void *ctx);   /* 可为 NULL；返回 FND_OK 才算起来 */
    int (*on_stop)(void *ctx);    /* 可为 NULL */
    void *ctx;
} samgr_ops_t;

typedef void (*samgr_state_cb_t)(samgr_id_t id, samgr_state_t from, samgr_state_t to);

typedef struct {
    samgr_id_t        id;         /* 主键，编译期固定（见 samgr_ids.h） */
    const char       *name;       /* 仅日志；也可作为兼容查找键 */
    const char       *iface_type; /* 兼容 fnd_service 的双键查找；可 NULL */
    uint8_t           stage;      /* samgr_stage_t */
    uint8_t           flags;      /* SA_F_* */
    const samgr_id_t *deps;       /* 依赖，以 0 结尾；可 NULL */
    const samgr_ops_t *ops;       /* 生命周期回调；可 NULL */
    const void       *iface;      /* 服务接口指针（通常指向 ops 表） */
    uint32_t          caps;       /* 能力位，与 fnd_cap 对齐 */
} samgr_sa_desc_t;

/* 容量。四集全开后服务约 15 个，32 留一倍余量。 */
#define SAMGR_MAX        32
#define SAMGR_STATE_SUBS  4
#define SAMGR_RESTART_MAX      3
#define SAMGR_RESTART_WINDOW_MS 60000u

/* ============================ 注册与发现 ============================ */

/* 注册一个服务。
 * @pre  d->iface 非空；d->name 非空；d->id 为 0 时自动分配（0xF000 起的兼容段）
 * @post 状态 REGISTERED；AUTO 服务等到 samgr_run_stage 才启动
 * @isr  禁止 */
int samgr_register(const samgr_sa_desc_t *d);

/* 注册并直接置 READY（不跑 on_start）——"注册即就绪"。
 *
 * 适用于：调用本函数之前底层**早已初始化完毕**、没有独立启动动作可编排的服务
 * （组件在自身 xxx_init 末尾注册；svc_reg 包的是一批既有函数表）。
 * 这类服务没有生命周期，也就没有 FAULT/restart 语义。
 *
 * 与 samgr_register 的分工：后者只置 REGISTERED，等 samgr_run_stage 按阶段拉起。
 * 需要被编排、或需要 on_start 失败可 FAULT 的服务，用 samgr_register + SA_F_AUTO。
 *
 * 它曾经是 fnd_service 兼容层的落地函数。兼容层已下架，本函数保留 ——
 * 它是"无生命周期服务"的正式注册方式，不是历史包袱。
 *
 * @isr  禁止 */
int samgr_register_ready(const samgr_sa_desc_t *d);

/* 按 ID 取接口。服务未 READY 时返回 NULL（ONDEMAND 会触发懒启动）。
 * @isr  禁止（懒启动可能调 on_start） */
void *samgr_get(samgr_id_t id);

/* 兼容查找：按 name + iface_type 取接口（fnd_service_get 的落地）。
 * @isr  允许（只读表，临界区极短） */
const void *samgr_get_by_name(const char *name, const char *iface_type);

/* 等待服务就绪。
 * @pre  timeout_us 为 0 表示只查一次；OSAL_WAIT_FOREVER 表示一直等
 * @isr  禁止 */
int samgr_wait(samgr_id_t id, uint64_t timeout_us);

/* 兼容查找 + 等待（fnd_service_wait 的落地）。
 * @isr  禁止 */
int samgr_wait_by_name(const char *name, const char *iface_type, uint64_t timeout_us);

/* 按能力位找一个 READY 的服务（位必须全部满足）。找不到返回 0。
 * @isr  允许 */
samgr_id_t samgr_find_by_cap(uint32_t caps);

/* ============================ 编排与生命周期 ============================ */

/* 启动某个阶段的所有 AUTO 服务（按 deps 递归，环检测）。
 * @pre  该阶段的 deps 已在前序阶段就绪
 * @post 本阶段所有 AUTO 服务进入 READY 或 FAULT
 * @isr  禁止 */
int samgr_run_stage(uint8_t stage);

/* 显式启动 / 停止 / 重启。
 * restart 有限次：SAMGR_RESTART_MAX 次 / SAMGR_RESTART_WINDOW_MS，超限直接 FAULT。
 * @isr  禁止 */
int samgr_start(samgr_id_t id);
int samgr_stop(samgr_id_t id);
int samgr_restart(samgr_id_t id);

/* 服务状态 / 已注册数 / 容量 */
samgr_state_t samgr_state(samgr_id_t id);
uint32_t      samgr_count(void);
uint32_t      samgr_capacity(void);

/* 服务元信息查询（V0.8：svc 服务对接层用）。
 * @pre  id 非 0          @post 返回该服务声明值；服务不存在返回 0/NULL
 * @isr  允许 */
uint32_t    samgr_caps(samgr_id_t id);
const char *samgr_iface_type(samgr_id_t id);

/* 按 name + iface_type 找已登记服务的 ID；iface_type 为 NULL 时只按名匹配。
 * 找不到返回 0。
 * @isr  允许 */
samgr_id_t  samgr_id_by_name(const char *name, const char *iface_type);

/* 状态变化订阅（V0.8 / D-6：订阅表，容量 SAMGR_STATE_SUBS >= 2）。
 * 重复订阅同一回调幂等返回 FND_OK；表满返回 FND_E_FULL。
 * @pre  cb 非空；@post 每次状态变化按注册顺序回调（临界区外）
 * @isr  禁止 */
int samgr_subscribe_state(samgr_state_cb_t cb);

/* 清空（仅单测） */
void samgr_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* SAMGR_H */
