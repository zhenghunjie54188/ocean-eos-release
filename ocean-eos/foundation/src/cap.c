/*
 * cap.c —— 能力查询实现
 *
 * 只是一层映射：能力位来自 osal_caps()，资源存在性来自 devmgr / samgr。
 * 保持"零状态"，这样它可以在任何时机被调用（包括初始化早期）。
 *
 * 跨集引用只有一处：fnd_cap_has_role 转给 devmgr（hardware 集）。
 * 它被 EOS_SUB_HARDWARE 包住 —— 裁掉硬件服务集时这里退化成"没有这个角色"，
 * 而不是把 cap.c 拖进对 hardware 的硬依赖（那样 core-base 就裁不干净了）。
 */

#include <stddef.h>

#include "eos_subsys.h"

#include "fnd_boot.h"       /* fnd_printf：启动期输出的唯一安全路径 */
#include "fnd_cap.h"

#if EOS_SUB_HARDWARE
#include "fnd_devmgr.h"
#endif

#include "samgr.h"
#include "kal.h"

typedef struct {
    fnd_cap_t   cap;
    uint32_t    bit;
    const char *name;
} cap_map_t;

static const cap_map_t g_caps[] = {
    { FND_CAP_PREEMPT,  OSAL_CAP_PREEMPT,  "PREEMPT"  },
    { FND_CAP_PRIO,     OSAL_CAP_PRIO,     "PRIO"     },
    { FND_CAP_BLOCKING, OSAL_CAP_BLOCKING, "BLOCKING" },
    { FND_CAP_ISR_API,  OSAL_CAP_ISR_API,  "ISR_API"  },
    { FND_CAP_TIMER,    OSAL_CAP_TIMER,    "TIMER"    },
    { FND_CAP_STAT,     OSAL_CAP_STAT,     "STAT"     },
};

static const cap_map_t *lookup(fnd_cap_t cap)
{
    for (size_t i = 0; i < sizeof(g_caps) / sizeof(g_caps[0]); i++)
        if (g_caps[i].cap == cap) return &g_caps[i];
    return NULL;
}

uint32_t fnd_cap_mask(void)
{
    return osal_caps();
}

int fnd_cap_has(fnd_cap_t cap)
{
    const cap_map_t *m = lookup(cap);
    if (m == NULL) return 0;
    return (osal_caps() & m->bit) != 0u;
}

int fnd_cap_require(fnd_cap_t cap, const char *why)
{
    if (fnd_cap_has(cap)) return FND_OK;

    /* 用 fnd_printf 而不是 printf：printf 走 newlib 的 stdio 状态机，
     * 裸机上启动早期调它会扣缓冲甚至撞到未初始化的锁（见 apps/demo/app_main.c
     * 里"为什么删掉 __sinit/setvbuf"那段）。缺能力恰恰是启动早期最容易发生的事，
     * 这条诊断路径不能是"可能挂死"的那条。 */
    fnd_printf("[cap] 缺少能力 %s（需求方：%s）\n",
               fnd_cap_name(cap), (why != NULL) ? why : "未说明");
    return FND_E_UNSUP;
}

const char *fnd_cap_name(fnd_cap_t cap)
{
    const cap_map_t *m = lookup(cap);
    return (m != NULL) ? m->name : "?";
}

int fnd_cap_has_role(const char *role)
{
    if (role == NULL) return 0;
#if EOS_SUB_HARDWARE
    return fnd_devmgr_has_role(role);
#else
    /* 没有 device manager 就没有"角色"这个概念：返回 0 表示"不存在"，
     * 调用方（fnd_cap_require 等）会当成缺资源处理，不会静默当成存在。 */
    return 0;
#endif
}

int fnd_cap_has_service(const char *name, const char *iface)
{
    if (name == NULL || iface == NULL) return 0;
    return (samgr_get_by_name(name, iface) != NULL) ? 1 : 0;
}
