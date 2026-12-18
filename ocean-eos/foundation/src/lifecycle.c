/*
 * lifecycle.c —— 分层初始化
 *
 * 用数字级别而不是拓扑排序：简单、可预测、不会被循环依赖绕住。
 * 同级别内按注册顺序执行——这是唯一需要"顺序意识"的地方，写进文档即可。
 */

#include <stddef.h>

#include "fnd_lifecycle.h"
#include "fnd_boot.h"

#define FND_INIT_MAX_HOOKS 24

typedef struct {
    fnd_init_fn fn;
    const char *name;
    uint8_t     level;
    uint8_t     used;
} hook_t;

static hook_t   g_hooks[FND_INIT_MAX_HOOKS];
static uint32_t g_hook_count;
static int32_t  g_last_level = -1;

/* 是否已经跑过一遍，以及那一次的返回码。
 *
 * 为什么需要：run_all 以前可以重复调用，第二次会把所有 hook **再执行一遍** ——
 * board_register 重复注册设备表、hdf_init 重复 probe、组件重复 init。
 * 当前只有 app_main 调一次，所以没暴露；但"重启"这类流程一旦接进来，
 * 症状会是"第二次启动设备表里全是重复项"，而且日志看起来完全正常。
 * 幂等化之后，重复调用只是拿回上次的结论。 */
static int      g_ran;
static int32_t  g_last_rc = FND_OK;

int fnd_lifecycle_register(uint8_t level, fnd_init_fn fn, const char *name)
{
    if (fn == NULL) return FND_E_INVAL;
    if (level > FND_INIT_MAX) return FND_E_INVAL;

    for (uint32_t i = 0; i < FND_INIT_MAX_HOOKS; i++) {
        if (!g_hooks[i].used) {
            g_hooks[i].used  = 1;
            g_hooks[i].fn    = fn;
            g_hooks[i].name  = name;
            g_hooks[i].level = level;
            g_hook_count++;
            return FND_OK;
        }
    }
    return FND_E_FULL;
}

int fnd_lifecycle_run_all(void)
{
    if (g_ran) return (int)g_last_rc;      /* 幂等：见 g_ran 的说明 */

    int fatal = FND_OK;

    for (uint8_t lvl = 0; lvl <= FND_INIT_MAX; lvl++) {
        g_last_level = (int32_t)lvl;

        for (uint32_t i = 0; i < FND_INIT_MAX_HOOKS; i++) {
            if (!g_hooks[i].used || g_hooks[i].level != lvl) continue;

            /* 每一步先打点再执行。启动期崩溃最难查的地方就是"崩在第几个 hook"：
               没有这条，只能看到"标题之后什么都没了"；有了它，最后一行 [init]
               就是崩点，不用再跑一轮加打印。
               用 fnd_printf 直写而不是 printf：log 自己就是被初始化的对象之一，
               且 nano 下 stdout 缓冲会把这行扣住。 */
            fnd_printf("[init] %u %s\n", (unsigned)lvl,
                       (g_hooks[i].name != NULL) ? g_hooks[i].name : "?");

            int rc = g_hooks[i].fn();

#if defined(EOS_ISR_GUARD_SELFTEST) && EOS_ISR_GUARD_SELFTEST && defined(__arm__)
            /* 逐 hook 追踪 BASEPRI：ARM_CM4F 的临界区靠它实现，vPortExitCritical
             * 在嵌套归零时才恢复。若某个 hook 进入临界区后走了没 exit 的分支，
             * BASEPRI 会停在 configMAX_SYSCALL_INTERRUPT_PRIORITY，把 SysTick
             * （最低优先级）永久屏蔽 —— tick 不来、任务从不被调度，
             * 而启动日志一切正常。这条打印把"哪一步泄漏"一次定位。 */
            {
                uint32_t bp = 0u;
                __asm volatile ("mrs %0, basepri" : "=r"(bp));
                fnd_printf("[isr-diag] after %s: basepri=%u\n",
                           (g_hooks[i].name != NULL) ? g_hooks[i].name : "?", (unsigned)bp);
            }
#endif

            if (rc == FND_OK) continue;

            fnd_printf("[init] %s 失败 rc=%d\n",
                       (g_hooks[i].name != NULL) ? g_hooks[i].name : "?", rc);

            /* 失败策略（04 §4.2.4，V0.8 D-3 改口径：只记录，不降级）：
               SERVICE 及更早失败 = 记录为首个致命失败码并返回；
               更晚的失败记录后继续，由组件自行降级。
               不实现"安全模式"（原注释承诺过但无实现，已按 §14 决策改口径）。 */
            if (lvl <= FND_INIT_SERVICE && fatal == FND_OK) fatal = rc;
        }
    }
    g_ran = 1;
    g_last_rc = fatal;
    return fatal;
}

uint32_t fnd_lifecycle_count(void) { return g_hook_count; }
int32_t  fnd_lifecycle_last_level(void) { return g_last_level; }

void fnd_lifecycle_reset(void)
{
    for (uint32_t i = 0; i < FND_INIT_MAX_HOOKS; i++) g_hooks[i].used = 0;
    g_hook_count = 0;
    g_last_level = -1;
    g_ran        = 0;          /* 复位后允许再跑一遍（仅单测用） */
    g_last_rc    = FND_OK;
}
