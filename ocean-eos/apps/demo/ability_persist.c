/*
 * ability_persist.c —— 启动计数持久化（V0.1 T3 / P6 / P11）
 *
 * 这条 Ability 的作用不是"记个数"，而是把三条链一次性接通：
 *   ability → kv（组件）→ fnd_config（Foundation，经钩子）→ hdf storage 角色
 *
 * 它同时是 P14 的证据：kv 与 log 两个组件在此之前没有被 demo 调用过，
 * --gc-sections 之后固件里根本没有它们，"组件完成"在产物上无痕迹。
 *
 * 降级策略（不允许假装成功）：
 *   无 storage 角色 → 打印 WARN，boot 计数只存在于本次运行，明确写出"不持久"。
 *   host 板的 flash 是内存实现（driver/controller/host/host_flash_ll.c），
 *   进程重启即清零，所以 host 上永远是 #1；**这不是 bug，是模拟后端的天花板**。
 */

#include <stddef.h>
#include <stdint.h>

#include "fnd_ability.h"
#include "fnd_config.h"
#include "kv.h"
#include "log.h"
#include "samgr.h"

#include "demo_abilities.h"

#define CFG_KEY_BOOT "sys.boot_count"

static uint32_t g_boots;
static uint8_t  g_persistent;

static int persist_create(void)
{
    /* V0.9 D-7：kv 由 AUTO 编排在 DEVICE 阶段启动（deps devmgr）。
       这里不再直接 kv_init()：取服务是否 READY 判定是否有存储，FAULT/NULL 即降级。 */
    int rc = (samgr_get(SA_ID_KV) != NULL) ? KV_OK : KV_E_NODEV;
    const char *why = (rc != KV_OK) ? "无存储设备" : NULL;

    g_persistent = (why == NULL && kv_bind_config() == KV_OK);
    if (why == NULL && !g_persistent) why = "config 绑定失败";

    uint32_t n = 0;
    if (g_persistent) (void)fnd_config_get_u32(CFG_KEY_BOOT, &n, 0);  /* 未命中会先回读持久层 */
    g_boots = n + 1u;

    if (g_persistent) {
        (void)fnd_config_set_u32(CFG_KEY_BOOT, g_boots);               /* set 内部触发落盘 */
        /* 落盘失败不回滚：本次值仍有效，只是下次上电回到旧值 */
        if (kv_commit() != KV_OK) { g_persistent = 0; why = "kv_commit 失败"; }
    }

    if (g_persistent)
        LOG_INFO("persist", "boot #%u（kv gen=%u page=%u）", (unsigned)g_boots,
                 (unsigned)kv_generation(), (unsigned)kv_active_page());
    else
        LOG_INFO("persist", "boot #%u（%s：仅本次有效，kv_init=%d）",
                 (unsigned)g_boots, why, rc);
    return 0;
}

static int persist_start(void) { return 0; }
static void persist_stop(void) { }
static void persist_destroy(void) { }

uint32_t demo_boots(void) { return g_boots; }
int demo_boots_persistent(void) { return g_persistent ? 1 : 0; }

const fnd_ability_t *demo_ability_persist(void)
{
    static const fnd_ability_t ab = {
        .name = "ability.persist",
        .on_create = persist_create, .on_start = persist_start,
        .on_stop = persist_stop, .on_destroy = persist_destroy,
    };
    return &ab;
}
