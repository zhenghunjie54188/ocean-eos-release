/*
 * test_component_svc.c —— 组件服务总线登记（V0.6 / W6，验收 V6-8）
 *
 * 验证"组件把接口登记到 fnd_service，无头文件依赖方按名取用"这条链路。
 * 只挑两个无硬件依赖的组件（log / proto）做端到端断言 —— kv/fs/ota/net
 * 的登记点在各自 init 里，由它们的组件用例覆盖（这四类 init 依赖 flash / lwip，
 * 无法在一条纯 fnd 用例里拉起）。
 *
 * 语义：裁掉组件时 samgr_get_by_name 返回 NULL，依赖方可降级，而不是链接失败。
 */

#include <stdio.h>
#include <stdarg.h>

#include "config_components.h"
#include "samgr.h"
#include "fnd_boot.h"
#include "log.h"
#include "proto.h"

/* 依赖 storage.main 角色的组件：只在被选配时才断言（min 构建里可能没有 fs/ota）。
 * 宏来自 resolve_components.py 生成的 config_components.h（CONFIG_COMP_<NAME>）。 */
#ifdef CONFIG_COMP_FS
#include "fs.h"
#endif
#ifdef CONFIG_COMP_KV
#include "kv.h"
#endif
#ifdef CONFIG_COMP_OTA
#include "ota.h"
#endif

/* V0.9 D-7：只登记（不初始化）的组件入口（与 apps/demo/demo_components.c 同一契约） */
#ifdef CONFIG_COMP_LOG
extern int log_register(void);
#endif
#ifdef CONFIG_COMP_KV
extern int kv_register(void);
#endif
#ifdef CONFIG_COMP_FS
extern int fs_register(void);
#endif
#ifdef CONFIG_COMP_OTA
extern int ota_register(void);
#endif
#ifdef CONFIG_COMP_PROTO
extern int proto_register(void);
#endif

static int g_pass, g_fail;
static const char *g_cur;

static void t_begin(const char *n) { g_cur = n; printf("[ RUN      ] %s\n", n); }
static void t_pass(void) { g_pass++; printf("[       OK ] %s\n", g_cur); }
static void t_fail(const char *fmt, ...)
{
    va_list ap;
    g_fail++;
    printf("[     FAIL ] %s  ", g_cur);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

#define CHECK(cond, ...) do { if (!(cond)) { t_fail(__VA_ARGS__); return; } } while (0)

static void test_component_registration(void)
{
    t_begin("T1 组件服务总线登记（log / proto）");

    samgr_reset();
    CHECK(samgr_count() == 0u, "reset 后服务数应为 0");

    /* 未 init 就查 → NULL（不链接失败） */
    CHECK(samgr_get_by_name("log", LOG_SVC_IFACE) == NULL, "未 init 却查到 log 服务");
    CHECK(samgr_get_by_name("proto", PROTO_SVC_IFACE) == NULL, "未 init 却查到 proto 服务");

    /* log：init 后登记（用 no-thread 变体，避免在纯 fnd 用例里拉线程） */
    CHECK(log_init_ex(LOG_LVL_NONE, 0) == LOG_OK, "log init 失败");
    const log_svc_t *lsvc = samgr_get_by_name("log", LOG_SVC_IFACE);
    CHECK(lsvc != NULL, "log 未登记到服务总线");
    if (lsvc != NULL) CHECK(lsvc->init != NULL && lsvc->get_stat != NULL,
                            "log svc 函数指针缺失");

    /* proto：幂等 init 登记 */
    CHECK(proto_init() == PROTO_OK, "proto init 失败");
    const proto_svc_t *psvc = samgr_get_by_name("proto", PROTO_SVC_IFACE);
    CHECK(psvc != NULL, "proto 未登记到服务总线");
    if (psvc != NULL) CHECK(psvc->frame_decode != NULL && psvc->crc16 != NULL,
                            "proto svc 函数指针缺失");

    /* 类型不符必须取不到（双键校验） */
    CHECK(samgr_get_by_name("log", "kv") == NULL, "iface 类型不符却取到了接口");

    t_pass();
}

/* ─────────────────────── T2 依赖缺失的两种降级（V6-8）───────────────────────
 *
 * V6-8 的第二半句是"裁组件后依赖方返回 NODEV 而非链接失败"。这里把它拆成两条可断言的事实：
 *   1) 服务总线：未登记的服务按名取用返回 NULL（不是链接失败，也不是野指针）
 *   2) 组件：依赖的 HDF 角色 storage.main 不存在时，init 返回各自的 *_E_NODEV
 *
 * 本用例在 hdf 注册表为空的前提下跑（T1 只碰服务总线，不注册设备），
 * 所以 fs/kv/ota 的 storage.main 必然缺失 —— 正好是"板上没有该角色"的等价场景
 * （verify S3a 对 stm32f4ve-devebox 每条都打这条 WARN）。
 */
static void test_missing_dependency(void)
{
    t_begin("T2 依赖缺失返回 NODEV（服务总线 + 组件）");

    CHECK(samgr_get_by_name("no.such.svc", "no.such.iface") == NULL,
          "未登记服务竟取到接口（应为 NULL，依赖方据此降级）");

#ifdef CONFIG_COMP_FS
    CHECK(fs_init() == FS_E_NODEV, "无 storage.main 时 fs_init 应返回 FS_E_NODEV");
#endif
#ifdef CONFIG_COMP_KV
    CHECK(kv_init() == KV_E_NODEV, "无 storage.main 时 kv_init 应返回 KV_E_NODEV");
#endif
#ifdef CONFIG_COMP_OTA
    CHECK(ota_init() == OTA_E_NODEV, "无 storage.main 时 ota_init 应返回 OTA_E_NODEV");
#endif

    t_pass();
}

/* ─────────────────────── T3 AUTO 编排与阶段门控（V0.9 / V9-5 D-7）───────────────────────
 *
 * 六组件由 samgr_register_ready（init 即 READY）迁到 SA_F_AUTO：
 *   - 登记后状态必须是 REGISTERED（不是 READY），samgr_get 取不到；
 *   - 只有跑到所属阶段 samgr_run_stage 才启动 on_start：
 *       SERVICE: log；DEVICE: kv / fs / net；READY: proto / ota；
 *   - 本用例未初始化 hdf（无 storage.main）：DEVICE 阶段 kv/fs/ota 初始化返回 NODEV
 *     → on_start 失败 → 该服务 FAULT，不静默 READY（也不拖垮其它服务）；
 *   - net 不在本用例登记（lwIP 需完整网络栈，由 net 组件用例覆盖）。 */
static void test_auto_stage(void)
{
    t_begin("T3 六组件 AUTO 编排：阶段门控 / 未到阶段不 READY / 无存储即 FAULT");

    samgr_reset();
    /* 真实启动里基础服务（base/ipc/config/event/devmgr...）由 fnd_boot_core 先登记；
       这里同样先登记，才能测到 log 的 deps=base 与 kv/fs 的 deps=devmgr 生效。 */
    CHECK(fnd_services_register() == FND_OK, "fnd_services_register 失败");

#ifdef CONFIG_COMP_LOG
    CHECK(log_register() == FND_OK, "log_register 失败");
    CHECK(samgr_state(SA_ID_LOGR) == SAMGR_REGISTERED, "log 登记后应为 REGISTERED");
    CHECK(samgr_get(SA_ID_LOGR) == NULL, "log 未到 SERVICE 阶段不应可取");
#endif
#ifdef CONFIG_COMP_KV
    CHECK(kv_register() == FND_OK, "kv_register 失败");
    CHECK(samgr_state(SA_ID_KV) == SAMGR_REGISTERED, "kv 登记后应为 REGISTERED");
#endif
#ifdef CONFIG_COMP_FS
    CHECK(fs_register() == FND_OK, "fs_register 失败");
    CHECK(samgr_state(SA_ID_FS) == SAMGR_REGISTERED, "fs 登记后应为 REGISTERED");
#endif
#ifdef CONFIG_COMP_OTA
    CHECK(ota_register() == FND_OK, "ota_register 失败");
    CHECK(samgr_state(SA_ID_OTA) == SAMGR_REGISTERED, "ota 登记后应为 REGISTERED");
#endif
#ifdef CONFIG_COMP_PROTO
    CHECK(proto_register() == FND_OK, "proto_register 失败");
    CHECK(samgr_state(SA_ID_PROTO) == SAMGR_REGISTERED, "proto 登记后应为 REGISTERED");
#endif

    (void)samgr_run_stage((uint8_t)SAMGR_STAGE_SERVICE);
#ifdef CONFIG_COMP_LOG
    CHECK(samgr_state(SA_ID_LOGR) == SAMGR_READY, "SERVICE 阶段后 log 应 READY");
#endif
#ifdef CONFIG_COMP_KV
    CHECK(samgr_state(SA_ID_KV) == SAMGR_REGISTERED, "SERVICE 阶段不应启动 kv（属 DEVICE）");
#endif
#ifdef CONFIG_COMP_PROTO
    CHECK(samgr_state(SA_ID_PROTO) == SAMGR_REGISTERED, "SERVICE 阶段不应启动 proto（属 READY）");
#endif

    (void)samgr_run_stage((uint8_t)SAMGR_STAGE_DEVICE);
#ifdef CONFIG_COMP_KV
    CHECK(samgr_state(SA_ID_KV) == SAMGR_FAULT, "无 storage.main 时 kv 应 FAULT（不静默 READY）");
#endif
#ifdef CONFIG_COMP_FS
    CHECK(samgr_state(SA_ID_FS) == SAMGR_FAULT, "无 storage.main 时 fs 应 FAULT");
#endif
#ifdef CONFIG_COMP_OTA
    CHECK(samgr_state(SA_ID_OTA) == SAMGR_REGISTERED, "DEVICE 阶段不应启动 ota（属 READY）");
#endif
#ifdef CONFIG_COMP_PROTO
    CHECK(samgr_state(SA_ID_PROTO) == SAMGR_REGISTERED, "DEVICE 阶段不应启动 proto（属 READY）");
#endif

    (void)samgr_run_stage((uint8_t)SAMGR_STAGE_READY);
#ifdef CONFIG_COMP_PROTO
    CHECK(samgr_state(SA_ID_PROTO) == SAMGR_READY, "READY 阶段后 proto 应 READY");
    CHECK(samgr_get(SA_ID_PROTO) != NULL, "READY 后 proto 应可取");
#endif
#ifdef CONFIG_COMP_OTA
    CHECK(samgr_state(SA_ID_OTA) == SAMGR_FAULT, "READY 阶段无 storage.main 时 ota 应 FAULT");
#endif

    t_pass();
}

int main(void)
{
    printf("=== 组件服务总线登记（V0.6 / W6 + V0.9 D-7 AUTO 编排）===\n");

    test_component_registration();
    test_missing_dependency();
    test_auto_stage();

    printf("\n─────────────────────────────\n");
    printf("PASS %d   FAIL %d\n", g_pass, g_fail);
    printf("─────────────────────────────\n");
    return (g_fail == 0) ? 0 : 1;
}
