/*
 * svc_reg.c —— 把既有基础服务登记进 SAMGR（V0.7 收口）
 *
 * 为什么单独一个文件：
 *   runtime / config / event / base / devmgr 这五个在 V0.6 就有了，只是从没被
 *   "发现"过 —— 调用方只能直接 include 它们的头。V0.7 把它们登记成 SA，
 *   让"按 ID 查能力"这条路对它们也成立。
 *
 *   集中在一处而不是散进各自实现，是因为它们都只是"给既有函数包一张 ops 表"，
 *   没有自己的初始化逻辑；分散改各自的 .c 反而增加跨文件改动面。
 *
 * 注册语义：samgr_register_ready —— 这些服务在被调用时底层早已就绪
 *   （config 是惰性默认值、event 在 fnd_event_init 后可用、devmgr 在 hdf_init 后），
 *   用 register_ready 表示"现在就能用"，与 V0.6 的直调行为一致。
 *
 * 幂等：重复调用只会第一次生效（fnd_boot_summary 与 app 都可能调）。
 *
 * 裁剪（V0.7.1）：本文件属 core-base（samgr 集），永远被编进去；但它登记的
 *   可裁服务必须跟着 EOS_SUB_* 走 —— 否则裁掉 runtime 后这里仍然引用
 *   fnd_config_get_str，链接期 undefined reference，而报错信息指不回配置文件。
 */

#include <stddef.h>
#include <string.h>

#include "eos_subsys.h"

#include "samgr.h"
#include "fnd_err.h"
#include "fnd_cap.h"
#include "fnd_boot.h"
#include "ipc.h"

#if EOS_SUB_RUNTIME
#include "fnd_task.h"
#endif
#if EOS_MBR_CONFIG
#include "fnd_config.h"
#endif
#if EOS_MBR_EVENT
#include "fnd_event.h"
#endif

#if EOS_MBR_DEVMGR
#include "fnd_devmgr.h"
#endif
#if EOS_MBR_SENSOR
#include "sensor.h"
#endif

#if EOS_MBR_DIST
#include "dist.h"
#endif
#if EOS_MBR_GUI
#include "gui.h"
#endif
#if EOS_MBR_AUDIO
#include "audio.h"
#endif

/* ─────────────────────────── ops 表 ─────────────────────────── */

typedef struct {
    void *(*lookup)(samgr_id_t id);
    int (*ready)(samgr_id_t id, uint64_t timeout_us);
    int (*send)(const ipc_msg_t *m);
} ipc_ops_t;

typedef struct {
    int (*cap_has)(fnd_cap_t cap);
    int (*has_role)(const char *role);
    int (*has_service)(const char *name, const char *iface);
} base_ops_t;

static const ipc_ops_t  g_ipc_ops  = { ipc_lookup, ipc_ready, ipc_send };
static const base_ops_t g_base_ops = {
    fnd_cap_has, fnd_cap_has_role, fnd_cap_has_service
};

#if EOS_SUB_RUNTIME
typedef struct {
    int (*spawn)(const fnd_task_cfg_t *cfg);
} runtime_ops_t;

static const runtime_ops_t g_rt_ops  = { fnd_task_spawn };
#endif /* EOS_SUB_RUNTIME */

#if EOS_MBR_CONFIG
typedef struct {
    int (*get_str)(const char *key, char *buf, size_t len, const char *def);
    int (*set_str)(const char *key, const char *v);
} config_ops_t;

static const config_ops_t  g_cfg_ops = { fnd_config_get_str, fnd_config_set_str };
#endif /* EOS_MBR_CONFIG */

#if EOS_MBR_EVENT
typedef struct {
    int (*subscribe)(fnd_topic_t topic, fnd_event_handler_t h, void *arg);
    int (*publish)(fnd_topic_t topic, const void *data, size_t len, uint8_t sync);
    int (*publish_from_isr)(fnd_topic_t topic, const void *data, size_t len);
} event_ops_t;

static const event_ops_t   g_evt_ops = {
    fnd_event_subscribe, fnd_event_publish, fnd_event_publish_from_isr
};
#endif /* EOS_MBR_EVENT */

#if EOS_MBR_DEVMGR
typedef struct {
    fnd_dev_t (*get_role)(const char *role);
    int (*put)(fnd_dev_t dev);
    int (*has_role)(const char *role);
} devmgr_ops_t;

static const devmgr_ops_t g_dev_ops = {
    fnd_devmgr_get_role, fnd_devmgr_put, fnd_devmgr_has_role
};
#endif /* EOS_MBR_DEVMGR */

/* ─────────────────────────── 注册 ─────────────────────────── */

/* 每段都把 flags/caps/deps/ops 显式清一遍：
 * 以前是 memset 一次、各段只改需要的字段。看着省事，但只要有人调整段落顺序，
 * 上一段的设置就会漏到下一段（deps/ops 特别危险 —— 它们指向栈上残留）。
 * 显式重复三行，比"读懂哪几行没写"便宜得多。 */
#define SVC_DESC_RESET(p) do {      \
    memset(&(p), 0, sizeof(p));     \
    (p).flags = 0u;                 \
    (p).caps  = 0u;                 \
    (p).deps  = NULL;               \
    (p).ops   = NULL;               \
} while (0)

/* 注册一段，把"已存在"当成成功。
 *
 * 为什么 E_STATE 不算失败：本函数是幂等的（`done` 标志），但只要有一轮里
 * 某个服务注册失败，`done` 就不会置位，下一次调用会把**已经成功的那几个**
 * 再注册一遍，它们返回 E_STATE。若把 E_STATE 当失败，worst 永远非 OK，
 * `done` 永远不置位 —— 一次偶发失败会让这个函数此后每次都报错，
 * 而且错误码指向的是早就成功的服务。 */
#define SVC_TRY(expr) do {                                              \
    int rc_ = (expr);                                                   \
    if (rc_ != FND_OK && rc_ != FND_E_STATE && worst == FND_OK) worst = rc_; \
} while (0)

int fnd_services_register(void)
{
    static int done;
    if (done) return FND_OK;

    samgr_sa_desc_t d;
    int worst = FND_OK;

    /* ipc（core-base，恒开） */
    SVC_DESC_RESET(d);
    d.id         = SA_ID_IPC;
    d.name       = "ipc";
    d.iface_type = "ipc_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_EARLY;
    d.iface      = &g_ipc_ops;
    SVC_TRY(samgr_register_ready(&d));

    /* base（core-base，恒开） */
    SVC_DESC_RESET(d);
    d.id         = SA_ID_BASE;
    d.name       = "base";
    d.iface_type = "base_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_EARLY;
    d.iface      = &g_base_ops;
    SVC_TRY(samgr_register_ready(&d));

#if EOS_SUB_RUNTIME
    /* runtime（成员启用时才有对应 ops；V0.9 起按成员宏守卫） */
    SVC_DESC_RESET(d);
    d.id         = SA_ID_RUNTIME;
    d.name       = "runtime";
    d.iface_type = "runtime_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_SERVICE;
    d.iface      = &g_rt_ops;
    SVC_TRY(samgr_register_ready(&d));
#endif /* EOS_SUB_RUNTIME */

#if EOS_MBR_CONFIG
    /* config */
    SVC_DESC_RESET(d);
    d.id         = SA_ID_CONFIG;
    d.name       = "config";
    d.iface_type = "config_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_SERVICE;
    d.iface      = &g_cfg_ops;
    SVC_TRY(samgr_register_ready(&d));
#endif /* EOS_MBR_CONFIG */

#if EOS_MBR_EVENT
    /* event */
    SVC_DESC_RESET(d);
    d.id         = SA_ID_EVENT;
    d.name       = "event";
    d.iface_type = "event_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_SERVICE;
    d.iface      = &g_evt_ops;
    d.deps       = (const samgr_id_t[]){ SA_ID_BASE, 0 };   /* 事件线程用 fnd_task */
    SVC_TRY(samgr_register_ready(&d));
#endif /* EOS_MBR_EVENT */

#if EOS_MBR_DEVMGR
    /* devmgr */
    SVC_DESC_RESET(d);
    d.id         = SA_ID_DEVMGR;
    d.name       = "devmgr";
    d.iface_type = "devmgr_iface";
    d.stage      = (uint8_t)SAMGR_STAGE_DEVICE;
    d.iface      = &g_dev_ops;
    SVC_TRY(samgr_register_ready(&d));
#endif /* EOS_MBR_DEVMGR */

#if EOS_MBR_SENSOR
    /* sensor（V0.8 做实）：hardware 集 / DEVICE 阶段 */
    SVC_TRY(sensor_register_svc());
#endif /* EOS_MBR_SENSOR */

#if EOS_MBR_GUI
    /* gui（V0.8 做实）：enhanced 集 / READY 阶段 */
    SVC_TRY(gui_register_svc());
#endif

#if EOS_MBR_AUDIO
    /* audio（V0.8 新增）：enhanced 集 / READY 阶段 */
    SVC_TRY(audio_register_svc());
#endif

#if EOS_MBR_DIST
    /* dist（enhanced 集，可裁）：**AUTO** 服务，由 run_stage(READY) 拉起。
     *
     * 为什么登记在这里而不是 dist_node_boot（板级）：
     *   那是"接线"（节点号 / 链路出口 / 回调），这是"登记谁是服务"。
     *   没有链路出口的构建里 dist 同样存在（本地 KV 与触发可用），
     *   把它绑在板级文件上会让"非链路构建没有 dist"变成既成事实。
     *
     * 这也是 V0.7 第一个真正走编排的服务 —— 在此之前 6 个组件 + 6 个基础服务
     * 全是"注册即就绪"，run_stage 的三段调用遍历不到任何 AUTO 服务，
     * 编排逻辑只有单测在验。 */
    SVC_TRY(dist_register());
#endif /* EOS_MBR_DIST */

    if (worst == FND_OK) done = 1;
    return worst;
}
